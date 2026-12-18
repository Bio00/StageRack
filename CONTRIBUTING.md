# Contributing

Thanks for your interest. StageRack is a small project with one main author; contributions are welcome when they fit its goals: **live reliability, zero added latency, small buffers, light CPU**.

## Before you start
- Open an issue first for anything bigger than a small fix, so we can agree on the approach.
- Bugs: please use **StageRack menu → Report a Problem…** and paste the report in the issue. Do not post sessions or files that contain private information.
- Questions about how it works: [docs/ARCHITETTURA.md](docs/ARCHITETTURA.md) (Italian) and [docs/MANUALE.md](docs/MANUALE.md).

## Building and testing
```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build
EXE=build/StageRack_artefacts/Release/StageRack.app/Contents/MacOS/StageRack
$EXE --selftest && $EXE --edit-selftest && $EXE --undo-selftest && $EXE --device-guard-test
arch -x86_64 $EXE --selftest      # Intel slice
```
All four must end with `ALL PASSED`. For changes that touch the audio path, include numbers from `--bench-device` or `--audio-quality-test`. Never allocate, lock without a bound, or log on the audio thread.

## Style
C++20, JUCE conventions already in the code (`juce::` always, no `using namespace`), UI strings in English, comments say *why*. Keep changes focused; update `docs/MANUALE.md` and `CHANGELOG.md` for user-visible changes.

## License of contributions
By submitting a pull request you agree that your contribution is licensed under the project's license (AGPL-3.0-or-later) and that you have the right to submit it (Developer Certificate of Origin: sign off with `git commit -s`). Do not submit code copied from closed-source or incompatibly licensed projects.

## AI assistants
If you use an AI assistant to prepare a contribution, it should follow [AGENTS.md](AGENTS.md); you remain responsible for what you submit.

## Conduct
Be respectful: see [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md).
