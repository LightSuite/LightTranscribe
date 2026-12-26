#include "core/mp4.h"
#include "core/ogg.h"
#include "core/resample.h"
#include "core/text.h"

#include <cmath>
#include <cstdio>

static int failed = 0, total = 0;
#define CHECK(x) do { ++total; if (!(x)) { ++failed; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static double level(const std::vector<float>& v)
{
    double s = 0;
    size_t a = v.size() / 4, b = v.size() * 3 / 4;
    for (size_t i = a; i < b; ++i)
        s += double(v[i]) * v[i];
    return std::sqrt(s / double(b - a));
}

static std::vector<float> tone(int rate, double hz, size_t chunk)
{
    std::vector<float> in, out;
    for (int i = 0; i < rate * 2; ++i)
        in.push_back(float(std::sin(2 * 3.14159265358979 * hz * i / rate)));
    Resampler r;
    CHECK(r.init(rate));
    for (size_t i = 0; i < in.size(); i += chunk)
        r.push(&in[i], in.size() - i < chunk ? in.size() - i : chunk, out);
    r.finish(out);
    return out;
}

int main()
{
    CHECK(is_web_url("https://www.youtube.com/watch?v=abc&list=x"));
    CHECK(is_web_url("HTTP://a.b/c"));
    CHECK(!is_web_url("--exec=calc"));
    CHECK(!is_web_url("file:///C:/x"));
    CHECK(!is_web_url("https://"));
    CHECK(!is_web_url("https:///x"));
    CHECK(!is_web_url("https://a.b/ --exec"));
    CHECK(!is_web_url("https://a.b/\"x"));
    CHECK(!is_web_url(""));

    auto jobs = split_jobs(" https://a.b/1 \r\n\r\nhttps://a.b/1\n\"C:\\x y.mp4\"");
    CHECK(jobs.size() == 2 && jobs[1] == "C:\\x y.mp4");
    CHECK(split_jobs(" \n ").empty());

    CHECK(safe_file_name("a/b: \"c\"?") == "a b c");
    CHECK(safe_file_name("..\\..\\x") == ".. .. x");
    CHECK(safe_file_name(" ... ") == "video");
    CHECK(safe_file_name("CON") == "_CON");
    CHECK(safe_file_name("nul.txt") == "_nul.txt");
    CHECK(safe_file_name("COM1") == "_COM1");
    CHECK(safe_file_name("Común") == "Común");
    std::string eñes;
    for (int i = 0; i < 100; ++i) eñes += "ñ";
    CHECK(safe_file_name("x" + eñes).size() == 119); // never half a character

    std::string s;
    CHECK(json_unquote("\"a\\u00f1 \\ud83d\\ude00 \\\"q\\\"\"", s) && s == "añ 😀 \"q\"");
    CHECK(json_unquote("\"\\ud83d\"", s) && s == "\xEF\xBF\xBD");
    CHECK(!json_unquote("null", s));
    CHECK(!json_unquote("\"\\u12\"", s));
    CHECK(!json_unquote("\"abc\\\"", s));
    CHECK(json_unquote(json_quote("a\"\\\n\x01ñ"), s) && s == "a\"\\\n\x01ñ");

    CHECK(find_percent("LTP   4.5%") == 4);
    CHECK(find_percent("progress = 100%") == 100);
    CHECK(find_percent("N/A%") == -1);
    CHECK(find_percent("none") == -1);

    auto seg = parse_srt("1\r\n00:00:00,000 --> 00:00:01,500\r\n Hola.\r\n\r\n2\n00:00:05,000 --> 01:00:06,000\n Chao\n\n");
    CHECK(seg.size() == 2 && seg[0].end_ms == 1500 && seg[1].end_ms == 3606000);
    CHECK(plain_text(to_paragraphs(seg)) == "Hola.\n\nChao" && to_paragraphs(seg)[1].start_ms == 5000);
    CHECK(parse_srt("").empty() && parse_srt("x --> y\nz").empty());
    CHECK(plain_text(to_paragraphs({ { 0, 1, " a" }, { 9000, 9001, " b" } })) == "a b"); // a pause inside a sentence
    CHECK(to_paragraphs({}).empty());
    CHECK(longest_repeat({ { 0, 1, " a" }, { 1, 2, "a" }, { 2, 3, "a " }, { 3, 4, "b" } }) == 3);

    Transcript t;
    t.title = "Una \"cita\"";
    t.source = "https://a.b/1";
    t.date = iso_date("20261225");
    t.language = "es";
    t.model = "m";
    t.seconds = 65.4;
    t.segments = { { 0, 1500, " Hola." }, { 5000, 6050, " Chao" } };
    CHECK(to_markdown(t) == "---\ntitle: \"Una \\\"cita\\\"\"\nsource: \"https://a.b/1\"\ndate: 2026-12-25\n"
                            "duration: \"0:01:05\"\nlanguage: \"es\"\nmodel: \"m\"\n---\n\n[0:00:00] Hola.\n\n[0:00:05] Chao\n");
    CHECK(to_json_line(t) == "{\"title\":\"Una \\\"cita\\\"\",\"source\":\"https://a.b/1\",\"author\":\"\",\"date\":\"2026-12-25\","
                             "\"seconds\":65,\"language\":\"es\",\"model\":\"m\",\"text\":\"Hola.\\n\\nChao\",\"segments\":["
                             "{\"start\":0.000,\"end\":1.500,\"text\":\"Hola.\"},{\"start\":5.000,\"end\":6.050,\"text\":\"Chao\"}]}\n");
    CHECK(iso_date("NA").empty() && clock_text(3661000) == "1:01:01");
    CHECK(is_collection_url("https://www.youtube.com/@canal/videos") && is_collection_url("https://youtube.com/playlist?list=PL1"));
    CHECK(!is_collection_url("https://www.youtube.com/watch?v=a&list=PL1") && !is_collection_url("https://evil.com/@x"));
    CHECK(is_media_name("a.b.MP4") && !is_media_name("a.txt") && !is_media_name("mp4"));
    CHECK(find_language("x: auto-detected language: es (p = 0.99)") == "es" && find_language("").empty());

    CHECK(classify_fetch_error("Sign in to confirm you're not a bot. Use --cookies") == FetchError::NeedsSession);
    CHECK(classify_fetch_error("[Instagram] x: login required") == FetchError::NeedsSession);
    CHECK(classify_fetch_error("Unsupported URL: https://a") == FetchError::Unsupported);
    CHECK(classify_fetch_error("Video unavailable") == FetchError::Unavailable);
    CHECK(classify_fetch_error("[x] a: Unable to download webpage: HTTP Error 404: Not Found") == FetchError::Unavailable);
    CHECK(classify_fetch_error("[youtube] a404_login-: Requested format is not available") == FetchError::Other);
    CHECK(classify_fetch_error("[youtube] removed1234: Sign in to confirm your age") == FetchError::NeedsSession);
    CHECK(classify_fetch_error("[Errno 11001] getaddrinfo failed") == FetchError::Network);
    CHECK(classify_fetch_error("Could not copy Chrome cookie database") == FetchError::CookiesLocked);
    CHECK(classify_fetch_error("odd") == FetchError::Other);

    const std::string h(64, 'A');
    CHECK(find_sha256(h + "  yt-dlp.exe.zip\n" + h + "  yt-dlp.exe\n", "yt-dlp.exe") == std::string(64, 'a'));
    CHECK(find_sha256(h + "  other\n", "yt-dlp.exe").empty());
    CHECK(find_sha256(std::string(64, 'z') + "  yt-dlp.exe", "yt-dlp.exe").empty());

    std::vector<Segment> endless(100, Segment{ 0, 1, " sin puntuar nada de nada" });
    CHECK(to_paragraphs(endless).size() == 2);

    // Two pages: a packet that goes from one to the other, and a short one.
    auto page = [](int flags, long long granule, std::vector<uint8_t> lacing, const std::string& body, int serial = 0) {
        std::string p = "OggS";
        p.push_back(0);
        p.push_back(char(flags));
        for (int i = 0; i < 8; ++i)
            p.push_back(char(granule >> (8 * i)));
        p.push_back(char(serial));
        p.append(11, '\0');
        p.push_back(char(lacing.size()));
        p.append(reinterpret_cast<const char*>(lacing.data()), lacing.size());
        return p + body;
    };
    const std::string two = page(2, -1, { 255 }, std::string(255, 'x')) + page(5, 960, { 10, 3 }, std::string(13, 'x'));
    const uint8_t* raw = reinterpret_cast<const uint8_t*>(two.data());
    OggReader ogg(raw, two.size());
    OggPacket pk;
    CHECK(ogg.next(&pk) && pk.data.size() == 265 && pk.granule == -1);
    CHECK(ogg.next(&pk) && pk.data.size() == 3 && pk.granule == 960 && pk.last && !ogg.next(&pk));
    CHECK(ogg.next_link() == 0);

    // Opus with two channels, and with six in four streams.
    const std::string stereo("OpusHead\1\2\x38\1\x80\xbb\0\0\0\0\0", 19);
    const std::string six("OpusHead\1\6\x38\1\x80\xbb\0\0\0\0\1\4\2\0\4\1\2\3\5", 27);
    auto parse = [](const std::string& h, OpusHeader* out) {
        const std::vector<uint8_t> exact(h.begin(), h.end());
        return parse_opus_header(exact.data(), exact.size(), out);
    };
    OpusHeader head;
    CHECK(parse(stereo, &head) && head.channels == 2 && head.skip == 312 && head.streams == 1 && head.coupled == 1);
    CHECK(parse(six, &head) && head.channels == 6 && head.streams == 4 && head.coupled == 2 && head.map[5] == 5);
    CHECK(!parse(six.substr(0, 26), &head) && !parse(stereo.substr(0, 18), &head));
    auto opus = [&](const std::string& h, int end, int serial) {
        return page(2, 0, { uint8_t(h.size()) }, h, serial) + page(0, 0, { 8 }, "OpusTags", serial) +
               page(end, 1920, { 3, 2 }, "\x78yz\x7b\2", serial);
    };
    auto next_link = [](const std::string& s) { return OggReader(reinterpret_cast<const uint8_t*>(s.data()), s.size()).next_link(); };
    const std::string one = opus(stereo, 4, 1), cut = opus(stereo, 0, 1);
    CHECK(next_link(one) == 0 && next_link("") == 0);
    CHECK(next_link(one + opus(six, 4, 2)) == one.size() && next_link(one + one) == one.size());
    CHECK(next_link(cut + one) == cut.size()); // the first one does not tell its end
    for (size_t lost = 1; lost < 5; ++lost)
        CHECK(next_link(one.substr(0, one.size() - lost) + one) == one.size() - lost);
    CHECK(next_link(page(2, 0, { 1 }, "a", 1) + page(2, 0, { 1 }, "b", 2) + page(0, 9, { 1 }, "a", 1)) == 0); // together

    unsigned seed = 1;
    int headers = 0;
    for (const std::string& good : { two, one, opus(six, 4, 1), one + opus(six, 4, 2) })
        for (int k = 0; k < 20000; ++k) { // damaged files: AddressSanitizer looks, so the memory has the exact size
            seed = seed * 1103515245 + 12345;
            std::string bad = k % 2 ? good : good.substr(0, seed / 65536 % (good.size() + 1));
            for (int j = 0; j < 4 && !bad.empty(); ++j) {
                seed = seed * 1103515245 + 12345;
                bad[seed / 65536 % bad.size()] = char(seed >> 8);
            }
            const std::vector<uint8_t> exact(bad.begin(), bad.end());
            OggReader o(exact.data(), exact.size());
            while (o.next(&pk)) {
                const std::vector<uint8_t> packet(pk.data.begin(), pk.data.end());
                headers += parse_opus_header(packet.data(), packet.size(), &head);
                opus_packet_samples(packet.data(), packet.size());
            }
            o.last_granule();
            o.next_link();
        }
    CHECK(headers > 10000); // the damage does not stop before the header

    // A video, and a sound that waits 5 s: two empty edits and the normal one.
    auto be = [](unsigned long long v, int n) {
        std::string b;
        while (n--)
            b.push_back(char(v >> (8 * n)));
        return b;
    };
    auto box = [&](const char* type, const std::string& in) { return be(in.size() + 8, 4) + type + in; };
    auto movie = [&](int version, const std::string& sound_edits) {
        const int n = version ? 8 : 4;
        auto track = [&](const char* kind, const std::string& edits) {
            return box("trak", box("edts", box("elst", be((unsigned long long)version << 24, 4) + be(3, 4) + edits)) +
                                   box("mdia", box("hdlr", be(0, 8) + kind + be(0, 13))));
        };
        return box("mvhd", be((unsigned long long)version << 24, 4) + be(0, 2 * n) + be(1000, 4) + be(0, 80)) +
               track("vide", be(9000, n) + be(~0ull, n) + be(65536, 4)) + track("soun", sound_edits);
    };
    auto delay = [](const std::string& m) { return mp4_sound_delay(reinterpret_cast<const uint8_t*>(m.data()), m.size()); };
    for (int version : { 0, 1 }) {
        const int n = version ? 8 : 4;
        const std::string wait = be(2000, n) + be(~0ull, n) + be(65536, 4) + be(3000, n) + be(~0ull, n) + be(65536, 4);
        const std::string normal = be(7000, n) + be(1024, n) + be(65536, 4);
        CHECK(delay(movie(version, wait + normal)) == 5);
        CHECK(delay(movie(version, normal)) == 0);
        const std::string good = movie(version, wait + normal);
        bool sane = true;
        for (int k = 0; k < 20000; ++k) {
            seed = seed * 1103515245 + 12345;
            std::string bad = good.substr(0, seed / 65536 % (good.size() + 1));
            for (int j = 0; j < 3 && !bad.empty(); ++j) {
                seed = seed * 1103515245 + 12345;
                bad[seed / 65536 % bad.size()] = char(seed >> 8);
            }
            const std::vector<uint8_t> exact(bad.begin(), bad.end());
            sane = sane && mp4_sound_delay(exact.data(), exact.size()) >= 0;
        }
        CHECK(sane);
    }
    CHECK(delay("") == 0);

    for (int rate : { 8000, 16000, 22050, 24000, 44100, 48000, 96000 }) {
        auto v = tone(rate, 1000, 1024);
        CHECK(v.size() == 32000);
        CHECK(std::fabs(level(v) - 0.70710678) < 0.002);
        CHECK(tone(rate, 1000, 7) == v); // the size of the pieces changes nothing
    }
    CHECK(level(tone(48000, 10000, 4096)) < 0.001); // no aliasing
    Resampler r;
    CHECK(!r.init(0));
    printf("%d checks, %d failed\n", total, failed);
    if (!failed)
        puts("TEST_OK");
    return failed != 0;
}
