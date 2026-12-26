# LightTranscribe - Agent Guide

Native Windows program (C++17, Win32) that turns links and files into transcripts. Priorities: correct result, light, simple.

- `src\core\` - no Windows calls, tested in `src\tests\tests.cpp`. `text.*`: links, names, SRT, paragraphs, Markdown, JSON, errors of yt-dlp. `resample.*`: any rate to 16 kHz.
- `src\core\ogg.*` - pages of Ogg and header of Opus, the same as in LightConvert but for `next_link`: joined recordings are one file with several streams.
- `src\core\mp4.*` - how late the sound of an MP4 starts, which Windows does not tell.
- `src\platform\` - files, processes (job object, only two handles inherited), downloads (resume, SHA-256), sound (Media Foundation, no FFmpeg).
- `src\job.*` - pinned tools, one video (`transcribe`) and batches (`transcribe_all`). Used by the window and by `--auto`. Local files go to whisper in groups (`recognize_group`), so the model is loaded once; what is left when it fails is done one by one.
- `src\ui\window.cpp` - the window. The work runs in one thread and only posts messages.

Rules:
- `scripts\build.bat` must end in `BUILD_OK`. The limit is 500 KB. The tests also run with AddressSanitizer: here it is skipped if no Visual Studio has it, in CI it is an error.
- `download.cpp` uses WinHTTP in its asynchronous mode, so cancelling does not wait for the network.
- A new version of a tool changes its URL, SHA-256 and folder name together.
- What comes from a link goes to yt-dlp only after `--`, and only if `is_web_url` accepts it.
- whisper-cli and tar get relative names without accents: the user folder may have them.
- whisper-cli keeps `-mc 0`: with the text before as context, it skips sentences that repeat.
- What fails in a batch is told with its reason, and the others go on. Nothing is left out in silence.
- The format of `transcripts.jsonl` is an interface: add fields, do not rename them. `transcribe_all` looks for `,"source":` in it.
- Never commit, push, tag or publish unless the user asks.

## Agent-driven Windows UI QA (elevated end-to-end, always)

Follow the global canonical method (`Agent-driven Windows UI QA` in the
user-level AGENTS.md) in every test situation: criteria before the run,
negative controls, condition waits, validated `PrintWindow` captures,
deterministic final-state asserts (transcript files, `transcripts.jsonl`
interface fields, tool hashes/logs) to a numbered log, cleanup asserted. If
a surface ever runs elevated, drive and capture it only from a
same-integrity elevated helper (medium-integrity clicks on elevated windows
are dropped by UIPI) and declare UAC approvals; record blocked steps as
`BLOCKED`, never `PASS`.
