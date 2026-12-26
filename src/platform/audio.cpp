#include "platform/win.h"

#include "core/mp4.h"
#include "core/ogg.h"
#include "core/resample.h"

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mftransform.h>
#include <propvarutil.h>

#include <algorithm>

namespace {
template <class T> struct Com {
    T* p = nullptr;
    ~Com() { reset(); }
    void reset()
    {
        if (p)
            p->Release();
        p = nullptr;
    }
    T* operator->() const { return p; }
};

const DWORD kAudio = DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM);

bool read_format(IMFSourceReader* r, UINT32& rate, UINT32& channels)
{
    Com<IMFMediaType> t;
    return SUCCEEDED(r->GetCurrentMediaType(kAudio, &t.p)) &&
           SUCCEEDED(t->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate)) &&
           SUCCEEDED(t->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels)) && channels > 0 && channels <= 32;
}

const wchar_t* unreadable() { return tr(L"Windows no puede abrir el sonido de este archivo.", L"Windows cannot open the sound of this file."); }
const wchar_t* cancelled() { return tr(L"Cancelado.", L"Cancelled."); }

// The WAV that whisper reads. Any rate and number of channels go in.
class Wav {
public:
    explicit Wav(HANDLE f) : f_(f) {}
    bool open()
    {
        const unsigned char head[44] = {};
        DWORD n = 0;
        return WriteFile(f_, head, 44, &n, nullptr) != 0;
    }
    bool format(int rate, UINT32 channels)
    {
        if (channels_)
            rs_.finish(out_);
        channels_ = channels;
        return channels > 0 && channels <= 32 && rs_.init(rate);
    }
    bool add(const float* x, size_t frames)
    {
        mono_.resize(frames);
        for (size_t i = 0; i < frames; ++i) {
            float a = 0;
            for (UINT32 c = 0; c < channels_; ++c)
                a += x[i * channels_ + c];
            mono_[i] = a / float(channels_);
        }
        rs_.push(mono_.data(), frames, out_);
        return flush();
    }
    bool close(double& seconds)
    {
        rs_.finish(out_);
        if (!flush())
            return false;
        seconds = double(frames_) / Resampler::kOut;
        unsigned char head[44];
        auto u32 = [&](int at, DWORD x) { memcpy(head + at, &x, 4); };
        const DWORD bytes = DWORD(frames_ * 2);
        memcpy(head, "RIFF", 4);
        u32(4, bytes + 36);
        memcpy(head + 8, "WAVEfmt ", 8);
        u32(16, 16);
        u32(20, 0x00010001); // PCM, one channel
        u32(24, Resampler::kOut);
        u32(28, Resampler::kOut * 2);
        u32(32, 0x00100002); // 2 bytes, 16 bits
        memcpy(head + 36, "data", 4);
        u32(40, bytes);
        DWORD n = 0;
        return SetFilePointer(f_, 0, nullptr, FILE_BEGIN) == 0 && WriteFile(f_, head, 44, &n, nullptr);
    }
    bool empty() const { return !frames_; }

private:
    bool flush()
    {
        pcm_.resize(out_.size());
        for (size_t i = 0; i < out_.size(); ++i) {
            const float x = out_[i] * 32767.f;
            pcm_[i] = short(x > 32767.f ? 32767.f : x < -32768.f ? -32768.f : x);
        }
        frames_ += out_.size();
        out_.clear();
        DWORD n = 0;
        return frames_ < 2000000000ull && WriteFile(f_, pcm_.data(), DWORD(pcm_.size() * 2), &n, nullptr) &&
               n == pcm_.size() * 2;
    }
    HANDLE f_;
    UINT32 channels_ = 0;
    unsigned long long frames_ = 0;
    Resampler rs_;
    std::vector<float> mono_, out_;
    std::vector<short> pcm_;
};

bool finish(Wav& wav, double& seconds, std::wstring& error)
{
    const bool ok = wav.close(seconds);
    error = !ok ? tr(L"No se pudo escribir el audio temporal.", L"Could not write the temporary audio.")
            : wav.empty() ? tr(L"El video no tiene sonido.", L"The video has no sound.") : L"";
    return error.empty();
}

// ---- Ogg with Opus (voice messages): own reader, and the decoder of Windows ----

bool opus_types(IMFTransform* t, UINT32 channels)
{
    Com<IMFMediaType> in;
    if (FAILED(MFCreateMediaType(&in.p)))
        return false;
    in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    in->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Opus);
    in->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
    in->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels);
    if (FAILED(t->SetInputType(0, in.p, 0)))
        return false;
    for (DWORD i = 0;; ++i) {
        Com<IMFMediaType> out;
        GUID sub{};
        UINT32 n = 0;
        if (FAILED(t->GetOutputAvailableType(0, i, &out.p)))
            return false;
        out->GetGUID(MF_MT_SUBTYPE, &sub);
        out->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &n);
        if (sub == MFAudioFormat_Float && n == channels)
            return SUCCEEDED(t->SetOutputType(0, out.p, 0));
    }
}

bool new_sample(DWORD size, Com<IMFSample>& s, Com<IMFMediaBuffer>& b)
{
    return SUCCEEDED(MFCreateSample(&s.p)) && SUCCEEDED(MFCreateMemoryBuffer(size, &b.p)) && SUCCEEDED(s->AddBuffer(b.p));
}

bool opus_packet(IMFTransform* t, const OggPacket& p, LONGLONG at, std::vector<float>& out)
{
    out.clear();
    Com<IMFSample> s;
    Com<IMFMediaBuffer> b;
    BYTE* d = nullptr;
    if (!new_sample(DWORD(p.data.size()), s, b) || FAILED(b->Lock(&d, nullptr, nullptr)))
        return false;
    memcpy(d, p.data.data(), p.data.size());
    b->Unlock();
    b->SetCurrentLength(DWORD(p.data.size()));
    s->SetSampleTime(at * 625 / 3);
    if (FAILED(t->ProcessInput(0, s.p, 0)))
        return true; // damaged: the caller puts silence
    MFT_OUTPUT_STREAM_INFO info{};
    t->GetOutputStreamInfo(0, &info);
    for (;;) {
        Com<IMFSample> room;
        Com<IMFMediaBuffer> to;
        if (!new_sample(info.cbSize > 5760 * 8 ? info.cbSize : 5760 * 8, room, to))
            return false;
        MFT_OUTPUT_DATA_BUFFER o{};
        o.pSample = room.p;
        DWORD status = 0, n = 0;
        const HRESULT hr = t->ProcessOutput(0, 1, &o, &status);
        if (o.pEvents)
            o.pEvents->Release();
        if (FAILED(hr))
            return true;
        if (SUCCEEDED(to->Lock(&d, nullptr, &n))) {
            const float* x = reinterpret_cast<const float*>(d);
            out.insert(out.end(), x, x + n / 4);
            to->Unlock();
        }
    }
}

bool opus_link(const uint8_t* data, size_t size, Wav& wav, const std::atomic<bool>& cancel, const Progress& progress,
               std::wstring& error)
{
    error = unreadable();
    OggReader ogg(data, size);
    OggPacket p;
    OpusHeader h;
    if (!ogg.next(&p) || !parse_opus_header(p.data.data(), p.data.size(), &h) || h.streams > 1 || !ogg.next(&p))
        return false;
    // The first page says where the count starts: a piece of a longer stream does not start at 0.
    const long long last = ogg.last_granule();
    long long base = 0, sum = 0;
    for (OggReader look = ogg; look.next(&p);) {
        sum += opus_packet_samples(p.data.data(), p.data.size());
        if (p.granule >= 0) {
            base = p.last || p.granule < sum ? 0 : p.granule - sum;
            break;
        }
    }
    const long long total = last - base; // with what the decoder needs before the sound

    Com<IMFTransform> t;
    IMFActivate** list = nullptr;
    UINT32 count = 0;
    const MFT_REGISTER_TYPE_INFO in = { MFMediaType_Audio, MFAudioFormat_Opus };
    MFTEnumEx(MFT_CATEGORY_AUDIO_DECODER, MFT_ENUM_FLAG_SYNCMFT, &in, nullptr, &list, &count);
    for (UINT32 i = 0; i < count; ++i) {
        if (!t.p)
            list[i]->ActivateObject(IID_PPV_ARGS(&t.p));
        list[i]->Release();
    }
    CoTaskMemFree(list);
    const UINT32 ch = UINT32(h.channels);
    if (!t.p || !opus_types(t.p, ch) || !wav.format(48000, ch))
        return false;
    std::vector<float> block;
    long long at = 0;
    while (ogg.next(&p)) {
        if (cancel) {
            error = cancelled();
            return false;
        }
        const int samples = opus_packet_samples(p.data.data(), p.data.size());
        if (!samples)
            continue;
        if (!opus_packet(t.p, p, at, block))
            return false;
        block.resize(size_t(samples) * ch); // what the decoder hides counts as silence
        const long long skip = at < h.skip ? (h.skip - at < samples ? h.skip - at : samples) : 0;
        long long keep = samples - skip;
        if (total > h.skip && at + samples > total)
            keep = total - at - skip;
        at += samples;
        if (keep > 0 && !wav.add(block.data() + skip * ch, size_t(keep))) {
            error = tr(L"No se pudo escribir el audio temporal.", L"Could not write the temporary audio.");
            return false;
        }
        if (progress && total > 0)
            progress(int(at >= total ? 100 : at * 100 / total));
    }
    return true;
}

// Recordings that were joined are one file with several streams, one after the other.
bool decode_opus(const std::string& file, HANDLE f, double& seconds, const std::atomic<bool>& cancel,
                 const Progress& progress, std::wstring& error)
{
    const uint8_t* data = reinterpret_cast<const uint8_t*>(file.data());
    Wav wav(f);
    error = unreadable();
    if (!wav.open())
        return false;
    for (size_t at = 0, size = 0; at < file.size(); at += size) {
        size = OggReader(data + at, file.size() - at).next_link();
        if (!size)
            size = file.size() - at;
        auto part = [&](int p) {
            if (progress)
                progress(int((double(at) * 100 + double(size) * p) / double(file.size())));
        };
        if (!opus_link(data + at, size, wav, cancel, part, error))
            return false;
    }
    return finish(wav, seconds, error);
}

// ---- Everything else ----

double mp4_delay(const std::wstring& in)
{
    HANDLE f = CreateFileW(in.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return 0;
    double delay = 0;
    LARGE_INTEGER at{};
    for (int i = 0; i < 1000; ++i) {
        uint8_t h[16] = {};
        DWORD n = 0;
        if (!SetFilePointerEx(f, at, nullptr, FILE_BEGIN) || !ReadFile(f, h, sizeof h, &n, nullptr) || n < sizeof h)
            break;
        unsigned long long size = 0;
        const bool big = !h[0] && !h[1] && !h[2] && h[3] == 1;
        for (int k = big ? 8 : 0; k < (big ? 16 : 4); ++k)
            size = size << 8 | h[k];
        const unsigned head = big ? 16 : 8;
        if (size < head || size > (1ull << 62) - (unsigned long long)at.QuadPart)
            break;
        if (!memcmp(h + 4, "moov", 4)) {
            if (size > (64u << 20))
                break;
            std::vector<uint8_t> moov(size_t(size) - head);
            at.QuadPart += head;
            if (SetFilePointerEx(f, at, nullptr, FILE_BEGIN) && ReadFile(f, moov.data(), DWORD(moov.size()), &n, nullptr))
                delay = mp4_sound_delay(moov.data(), n);
            break;
        }
        at.QuadPart += (long long)size;
    }
    CloseHandle(f);
    return delay;
}

// Time of the first picture, in seconds. False if there is none.
bool first_picture(const std::wstring& in, double& at)
{
    const DWORD video = DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    Com<IMFSourceReader> r;
    if (FAILED(MFCreateSourceReaderFromURL(in.c_str(), nullptr, &r.p)))
        return false;
    r->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    if (FAILED(r->SetStreamSelection(video, TRUE)))
        return false;
    for (int i = 0; i < 100; ++i) {
        Com<IMFSample> s;
        DWORD flags = 0;
        LONGLONG time = 0;
        if (FAILED(r->ReadSample(video, 0, nullptr, &flags, &time, &s.p)) || (flags & MF_SOURCE_READERF_ENDOFSTREAM))
            return false;
        if (s.p) {
            at = double(time) / 1e7;
            return true;
        }
    }
    return false;
}

bool decode(const std::wstring& in, HANDLE f, double& seconds, const std::atomic<bool>& cancel,
            const Progress& progress, std::wstring& error)
{
    error = unreadable();
    Com<IMFSourceReader> r;
    Com<IMFMediaType> want;
    if (FAILED(MFCreateSourceReaderFromURL(in.c_str(), nullptr, &r.p)) || FAILED(MFCreateMediaType(&want.p)))
        return false;
    want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
    r->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    if (FAILED(r->SetStreamSelection(kAudio, TRUE))) {
        error = tr(L"El video no tiene sonido.", L"The video has no sound.");
        return false;
    }
    UINT32 rate = 0, channels = 0;
    Wav wav(f);
    if (FAILED(r->SetCurrentMediaType(kAudio, nullptr, want.p)) || !read_format(r.p, rate, channels) || !wav.open() ||
        !wav.format(int(rate), channels))
        return false;
    double duration = 0;
    PROPVARIANT v;
    PropVariantInit(&v);
    if (SUCCEEDED(r->GetPresentationAttribute(DWORD(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &v)) && v.vt == VT_UI8)
        duration = double(v.uhVal.QuadPart) / 1e7;
    PropVariantClear(&v);
    int last = -1;
    bool started = false;
    double zero = 0, given = 0; // where the video starts in the times of the sound, and the seconds already written
    for (;;) {
        if (cancel) {
            error = cancelled();
            return false;
        }
        Com<IMFSample> s;
        DWORD flags = 0;
        LONGLONG time = 0;
        if (FAILED(r->ReadSample(kAudio, 0, nullptr, &flags, &time, &s.p)) || (flags & MF_SOURCE_READERF_ERROR)) {
            error = tr(L"El sonido está dañado o incompleto.", L"The sound is damaged or incomplete.");
            return false;
        }
        // HE-AAC tells its real rate late.
        if ((flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) &&
            (!read_format(r.p, rate, channels) || !wav.format(int(rate), channels)))
            return false;
        if (s.p) {
            const double start = double(time) / 1e7;
            if (!started) {
                double picture = 0;
                zero = (first_picture(in, picture) ? std::min(picture, start) : start) - mp4_delay(in);
                started = true;
            }
            bool ok = true;
            // Sound that starts late or has a hole: without silence the subtitles would go ahead of the video.
            if (start - zero - given > 0.3 && start - zero < duration) {
                const std::vector<float> quiet(size_t(rate) * channels);
                while (ok && !cancel) {
                    const size_t n = std::min(size_t(rate), size_t(std::max(0.0, start - zero - given) * rate));
                    if (!n)
                        break;
                    ok = wav.add(quiet.data(), n);
                    given += double(n) / rate;
                }
            }
            Com<IMFMediaBuffer> b;
            BYTE* p = nullptr;
            DWORD len = 0;
            if (FAILED(s->ConvertToContiguousBuffer(&b.p)) || FAILED(b->Lock(&p, nullptr, &len)))
                return false;
            const size_t frames = len / 4 / channels;
            ok = ok && wav.add(reinterpret_cast<const float*>(p), frames);
            given += double(frames) / rate;
            b->Unlock();
            if (!ok) {
                error = tr(L"No se pudo escribir el audio temporal.", L"Could not write the temporary audio.");
                return false;
            }
        }
        if (progress && duration > 0) {
            const int pc = int(double(time) / 1e5 / duration);
            if (pc != last)
                progress(last = pc < 0 ? 0 : pc > 100 ? 100 : pc);
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
            break;
    }
    return finish(wav, seconds, error);
}
} // namespace

OggKind ogg_kind(const std::wstring& path)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return OggKind::No;
    uint8_t b[512] = {};
    DWORD n = 0;
    const BOOL read = ReadFile(f, b, sizeof b, &n, nullptr);
    CloseHandle(f);
    if (!read || n < 40 || memcmp(b, "OggS", 4))
        return OggKind::No;
    const std::string s(reinterpret_cast<char*>(b), n);
    return s.find("OpusHead") != std::string::npos         ? OggKind::Opus
           : s.find("\x01vorbis") != std::string::npos ? OggKind::Vorbis
                                                           : OggKind::No;
}

bool decode_to_wav(const std::wstring& in, const std::wstring& out, double& seconds, const std::atomic<bool>& cancel,
                   const Progress& progress, std::wstring& error)
{
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool ok = false;
    if (SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
        HANDLE f = CreateFileW(out.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            std::string file;
            if (ogg_kind(in) == OggKind::Opus)
                ok = read_file(in, file) && decode_opus(file, f, seconds, cancel, progress, error);
            else
                ok = decode(in, f, seconds, cancel, progress, error);
            CloseHandle(f);
        }
        MFShutdown();
    } else {
        error = tr(L"Falta Media Foundation (Windows N necesita el Media Feature Pack).",
                   L"Media Foundation is missing (Windows N needs the Media Feature Pack).");
    }
    if (SUCCEEDED(co))
        CoUninitialize();
    return ok;
}
