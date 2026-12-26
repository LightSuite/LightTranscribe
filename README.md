<p align="center"><img src="docs/screenshots/main.png" alt="Several files transcribed, with the text of the selected one" width="780"></p>

# LightTranscribe

**Links and videos to text, on your own PC.** A tiny native Windows app (C++17, Win32): one portable exe, no installer, no admin rights, no account.

Paste links (YouTube, Instagram and the other sites that yt-dlp knows), a YouTube list or channel, or add files and whole folders. The speech is recognized by Whisper large-v3-turbo on your graphics card, or on the processor if there is no NVIDIA card. Music and silence are skipped, so it does not invent text for them.

## Download

`LightTranscribe-v*-win64.zip` from [Releases](https://github.com/LightSuite/LightTranscribe/releases/latest): extract it and run `LightTranscribe.exe`. The exe is not signed, so SmartScreen can show a warning the first time. The ZIP has its `.sha256` to check it.

It needs Windows 10 or 11 of 64 bits, and disk for the engines: 1.8 GB with an NVIDIA card, 0.6 GB without.

## What you get

In `Documents\LightTranscribe`:

| File | For |
|---|---|
| `<title>.md` | Reading, notes and AI: title, link, author, date, duration and language on top (YAML), then paragraphs with their time |
| `<title>.srt` | Subtitles |
| `transcripts.jsonl` | Data: one line of JSON for each video of the folder, with the whole text and every segment in seconds |

## Batches

- Each transcript is saved as soon as it is ready, so cancelling loses only the one that was running.
- One bad file, link or folder does not stop the others. It is marked as failed, with the reason.
- Start the same batch again to do only what is missing: what is already in `transcripts.jsonl` is not repeated. One link or file by itself is always done again.
- Local files are recognized in groups, so the model is loaded once: twenty voice messages of 8 seconds took 7 seconds instead of 27. A group ends at 20 files or one hour of sound, because its temporary files take 110 MB for each hour. If the engine stops, the files that are left are done one by one.

## Speed

Six minutes of speech took about 10 seconds with an RTX 4090. With only the processor, a Ryzen 9 9900X, speech was done about 3 times faster than it lasts.

## First use

The exe is tiny because the engines are not inside. The first time it asks, and downloads to `%LOCALAPPDATA%\LightTranscribe\tools`:

| Tool | Size | Check |
|---|---|---|
| whisper.cpp b5907 | 736 MB with NVIDIA, 9 MB without | SHA-256 in the code |
| Whisper large-v3-turbo q5_0 | 574 MB | SHA-256 in the code |
| Silero VAD | 1 MB | SHA-256 in the code |
| yt-dlp, latest | 24 MB | SHA-256 list of its release |
| Deno, if it is not installed | 44 MB | SHA-256 in the code |

These downloads can be cancelled at any moment, and go on from where they were the next time. A file that does not match its SHA-256 is discarded.

When a download from a site fails and yt-dlp is more than a day old, it is updated and the download is tried again.

## Command line

```
LightTranscribe.exe --auto [options] <link, list, file or folder>...

--lang <code>    es, en, pt... (default: auto)
--out <folder>   default: Documents\LightTranscribe
--list <file>    more links or files, one per line
--firefox        use the session of Firefox
--cookies <file> use a cookies.txt
--model <file>   another whisper.cpp model
--cpu            do not use the graphics card
--download       allow the download of what is missing
```

One line of JSON for each video, also for what failed. If something is missing at the end of a batch, the count goes to stderr. Exit code: 0 all done, 1 some failed, 2 wrong use, 3 tools missing.

## Limits

- Instagram, and sometimes YouTube, ask for a login. Sign in with Firefox and choose **Session: Firefox**, or use a `cookies.txt`. Chrome and Edge lock their cookies. Large batches with your account can get it limited: use a secondary one.
- YouTube blocked an address without a session after about ten videos in fifteen minutes. A batch waits 5 to 10 seconds between links, which helps but does not prevent it.
- After 3 refusals in a row the batch stops, so the block does not get longer.
- Live streams, DRM and Instagram profiles are not supported. A link with several videos gives only the first one, except lists and channels of YouTube.
- Names, figures and technical words can be wrong. Check them before quoting. It does not tell who is speaking.
- Where the same sentences repeat, a subtitle can join several of them and stay too long. The text is complete.
- Files are opened with the codecs of Windows: MP4, MOV, MKV, WebM, MP3, M4A, WAV, FLAC and WMA. If a video has several sound tracks, the first one is used. OGG with Opus (voice messages of WhatsApp) and with Vorbis work too. Of several Vorbis recordings joined in one file only the first is transcribed, and it is told.
- Transcribe only what you may use: the terms of each site and the rights of the author still apply.

## Privacy

The sound and the text never leave the PC. The network is used only to get the videos and the tools. The last error is kept in `%LOCALAPPDATA%\LightTranscribe\last-error.log`.

## Building

`scripts\build.bat` with the C++ tools of Visual Studio: builds, runs the tests and checks the size. The tests run a second time with AddressSanitizer if a Visual Studio of the PC has it. `scripts\end-to-end.ps1` transcribes a known text with the real engines.

MIT License. whisper.cpp (MIT), yt-dlp (Unlicense), Deno (MIT), Whisper (MIT) and Silero VAD (MIT) are downloaded, never bundled.
