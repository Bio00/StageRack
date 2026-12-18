# Privacy

StageRack has **no telemetry, no analytics, no accounts and no background upload**. This is everything the app does on the network and with your data.

## What connects to the internet
- **Update check** (on by default; switch off in SETTINGS → Updates): at start-up and when you choose *Check for Updates…*, the app requests the public release list of this repository from `api.github.com`. GitHub, like any web server, sees your IP address and the generic user agent `StageRack-Updater`. No identifier, no session or system information is sent. If you accept an update, the zip is downloaded from `github.com`.
- Nothing else. Plugins you load may do their own network access (licensing, updates): that is outside StageRack.

## What stays on your Mac
Settings, plugin lists, logs (`dropouts.log`, `crashes.log`, `isolation.log`) and autosaves are in `~/Library/Application Support/StageRack/`. Performance test reports are in `~/Documents/StageRack Reports/`. macOS crash reports are in `~/Library/Logs/DiagnosticReports/`. You can delete any of these.

## Reporting a problem
**StageRack menu → Report a Problem…** builds a short report: StageRack and macOS version, Mac model, audio device name, buffer and rate, number of racks, the names of the plugins in use, the end of `dropouts.log` and `crashes.log`, and the name of the latest macOS crash report. Your home folder, user name, computer name and the session file name are replaced before it is shown. **You see the report before anything happens**, and then choose: copy it, save it as a zip (it can include the anonymised macOS crash report), or open a pre-filled GitHub issue in your browser. An issue on GitHub is **public**: review the text first. The app never sends a report by itself, and never includes your sessions, settings file, audio or plugin states.

*File → Export Logs…* is different: it saves a zip **with** your session and settings, without anonymising. It is meant for sending privately, and you should look at it before sharing.

## Microphone
The microphone permission is needed only because audio input devices are "microphone" devices for macOS. Audio is processed in memory and is not recorded or sent anywhere, except to the files that you ask the test tools to write.
