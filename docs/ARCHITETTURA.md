# StageRack — architettura e note per chi sviluppa

C++20 / JUCE 9 (submodule `libs/JUCE`, AGPLv3), CLAP in `libs/clap`. App universale arm64 + x86_64, macOS 11+. Il manuale utente è `MANUALE.md`, le misure `MISURE.md`, le novità `../CHANGELOG.md`.

## Build, test, strumenti
```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build
EXE=build/StageRack_artefacts/Release/StageRack.app/Contents/MacOS/StageRack
$EXE --selftest                         # + --edit-selftest, --undo-selftest, --device-guard-test
arch -x86_64 $EXE --selftest            # slice Intel
$EXE --session-check <file.stagerack>   # compatibilità di una sessione
$EXE --bench-device VST3 "<plugin.vst3>" <racks> <buffer> <scheda> --multicore-only [--per-rack N] [--input wav sec] [--seconds N] [--workers N]
scripts/package.sh                      # dist/ firmata ad-hoc + zip
scripts/release.sh                      # package + test + tag v<versione> + release GitHub (note = sezione CHANGELOG)
```
- `--bench-device` (CoreAudio reale, workgroup vero) è **l'unico benchmark affidabile**; `--bench` offline è pessimista.
- Altri strumenti (vedi `Source/Main.cpp`): `--plugin-probe`, `--watch-test`, `--spread-test`, `--handover-test`, `--automix-probe`, `--soak`, `--sandbox-test`, `--stress-lifecycle`, `--midi-loop-test`, `--param-probe`, `--tempo-probe`, `--thumb-probe`, `--guardian-test` (riavvio dopo crash), `--audio-quality-test` (batteria numerica sul suono, nessun audio sulle casse), `--check-update`, `--whats-new`, e render PNG senza scheda: `--render-racks`, `--render-session`, `--render-settings`, `--render-browser`, `--render-changelog`. `STAGERACK_UI_BENCH=<n>`, `STAGERACK_UI_SIMLIVE=1`, `STAGERACK_PAINT_STATS=1` misurano l'interfaccia. `STAGERACK_DATA_DIR` usa un'altra cartella dati (utile per le prove).
- La versione è `project VERSION` + `STAGERACK_VERSION_LABEL` in `CMakeLists.txt` e deve coincidere col tag git: l'updater li confronta. Il bundle id (`com.bio.stagerack`) non va cambiato: l'updater lo verifica e macOS lega a lui il permesso del microfono.
- Dati dell'app: `~/Library/Application Support/StageRack/` (`StageRack.settings`, `plugins.xml`, `latency.xml`, `dropouts.log`, `crashes.log`, `Autosave.stagerack`).

## Architettura (`Source/`)
- `Engine/AudioEngine` — il callback: i rack sono elaborati a **stadi** (catene e bus = stadio successivo, stesso callback), in parallelo adattivo (`WorkerPool`: thread real-time nel workgroup CoreAudio, P-core − 1); il grafo si calcola senza lock (`planGraph`) e si scambia sotto lock (`applyGraphLocked`); automixer, solo, master mute, compensazione di latenza (gruppi A-H), cache di canali e latenza del device (mai interrogare il HAL durante il disegno).
- `Engine/Rack` — 8 slot in serie, I/O, trim/gain smussati, meter, send/bus/uscite extra, rilevatore dell'automixer, bypass vero (`processBypassTransition`).
- Plugin a blocchi: `HopAligner` (spread: i calcoli pesanti dei plugin a periodo fisso vengono sfasati tra rack), `LiveRespreader` (riallineamento dal vivo con handover senza click), `CoreWakeAssist` (tiene sveglio un core solo per i plugin che aspettano davvero), hop watch per slot.
- `Engine/Session` — sessioni, snapshot (scene), cartelle, undo a snapshot con token, istanze parcheggiate. `Autosave`, `Guardian` (riavvio dopo un crash), `DeviceGuard`, `TempoEngine/TempoOutput/OscInput`, `MidiControl/MidiMap/MidiProfiles`, `DropoutMonitor/DropoutLog`, `PerfTest`, `SystemHealth.mm`, `RtLock` (attesa limitata), `RtGuard` (rileva allocazioni nel nostro codice audio), `CoreAudioProbe` (la prima chiamata CoreAudio in un processo figlio), `Features.h` (funzioni spegnibili).
- `Plugins/` — `PluginManager` (scansione fuori processo, cache delle latenze), `CLAPPluginFormat.mm` (host CLAP nostro), `Sandbox/` (plugin in un processo separato), `ParamTwins.h`, `AuWorkgroup.mm`.
- `Update/` — `Updater` (release GitHub, verifica, installer), `Changelog`.
- `UI/` — `MainComponent`, `RackComponent`, `TopBar`, `SendsPanel`, `PluginBrowser`, `PluginManagerWindow` (SETTINGS), `AudioDevicePanel`, `TempoWindow`, `MidiWindow`, `RackWindow` (vista Live), `AutomixerWindow`, `EditController`, `ProblemReport.h` / `LogExport.h`, `Theme.h`.
- Test: `Source/*Test.h` (in `--selftest`: Routing, Tempo, Midi, problem report; Edit, Undo, DeviceGuard separati), `Bench.h`.

## Cose misurate (non ripetere)
- Plugin a rete neurale a blocchi (hop di 192 campioni): quasi tutto il calcolo cade nel callback dell'hop (0,17-0,45 ms). Gli hop allineati tra istanze fanno picchi → lo **spread** li distribuisce. `prepareToPlay` azzera la fase → riallineare dopo ogni prepare.
- Un core in idle profondo costa ~0,25 ms per essere svegliato → il wake assist si accende solo per i tipi di plugin che aspettano davvero (misurato al primo hop dopo una pausa).
- Il workgroup CoreAudio è decisivo (il clock sale). Scartati perché senza effetto o peggio: spin dei worker, promozione QoS dei thread del plugin, carico fittizio, riscaldamento AMX, `VECLIB_MAXIMUM_THREADS=1`, rack in una coda asincrona.
- Il bypass VST3/AU di JUCE fa comunque girare il plugin; il nostro lo ferma (dissolvenza 10 ms, svuotamento della coda, ripresa sulla fase giusta). Il parallelo si accende solo se il lavoro seriale supera il 30% del budget: a vuoto i worker costavano ~35% di CPU a 16 campioni.
- Molte misure con tabelle: `MISURE.md`.

## Trappole
- **Uscita**: `shutdown` → `prepareToQuit` (chiude finestre, salva, chiude il device, distrugge i plugin) → `_Exit(0)`. Mai lasciar girare i distruttori JUCE. Un heap danneggiato da un plugin esplode al primo malloc successivo.
- Distruggere istanze VST3 fuori dal message loop crasha: nei test da riga di comando tenerle vive e uscire con `_Exit`. Il gemello del re-spread non va distrutto subito (`retirePlugin`).
- Callback CoreAudio di JUCE: canali **attivi compattati** → `setChannelMaps`; `outputChannel = -1` va saltato; `getXRunCount` non è affidabile.
- `juce::File::replaceWithText` scrive CRLF: per gli script passare `"\n"`.
- `CMAKE_OSX_DEPLOYMENT_TARGET` e `CMAKE_OSX_ARCHITECTURES` vanno impostati PRIMA di `project()` (controllo: `otool -l $EXE | grep minos`, `lipo -archs`). `-mcpu` solo via `-Xarch_arm64`.
- `.mm`: `<Cocoa/Cocoa.h>` prima di JUCE; `DONT_SET_USING_JUCE_NAMESPACE=1` → sempre `juce::`. Stringhe UTF-8: `"\xe2\x8c\x98" "C"`.
- PopupMenu asincroni: mai catturare `this` o plugin grezzi (SafePointer e rilettura). Stringhe tra thread solo sotto lock.
- `RackComponent` ha una cache di disegno propria (`RackCachedImage`): un repaint del genitore non basta, serve `MainComponent::repaintEverything()`. Il lavoro per fotogramma nel paint costa caro: ridisegnare solo su cambiamento.
- I processi figli dello stesso eseguibile (`--scan-plugin`, `--probe-latency`, `--coreaudio-probe`, `--srk-sandbox:`) devono marcarsi background prima di NSApplication, o compaiono nel Dock.
- Senza permesso del microfono CoreAudio dà ingressi muti senza errori (barra "NO MIC ACCESS"). La build è firmata come bundle da un POST_BUILD in CMake; per richiedere di nuovo il permesso: `tccutil reset Microphone com.bio.stagerack`.
- Icona: `scripts/make-icon.sh` (NSImage via `render-svg.swift`), non `ICON_BIG` di JUCE. Le build locali usano `AppIcon-Dev.icns`; `package.sh` rimette quella normale.

## Limiti noti / da verificare
- Vista Live con touch screen e secondo display veri; automixer con microfoni veri; Dante (scollega/ricollega); controller MIDI reali diversi da quelli provati; OSC dalla rete.
- Molti gesti dell'interfaccia (⌥/⇧-click, trascinamenti nella barra, popup OUT con ⌘-click) sono verificati solo dai test e dai render.
