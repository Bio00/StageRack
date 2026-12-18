<img src="Resources/Icon/StageRack-1024.png" width="128" alt="Icona di StageRack">

# StageRack

*English: [README.md](README.md)*

Host di plugin per l'audio dal vivo, (rack, snapshot, interfaccia scura). App universale (Apple Silicon e Intel), **macOS 11+**. In beta: provala prima di portarla su un palco vero.

- **[Manuale](docs/MANUALE.md)**: tutte le funzioni, scorciatoie e test.
- **[Misure](docs/MISURE.md)**: multicore, De-Feedback/EverClean, stabilità, automixer a confronto.
- **[Novità](CHANGELOG.md)** e [storia delle funzioni](docs/STORIA-FUNZIONI.md).

## Formati
AU (v2/v3), VST3, CLAP (host scritto da zero: JUCE non ospita CLAP), LV2.

## In breve
- **Latenza zero aggiunta**: tutti i rack, le catene, i bus e i send sono elaborati nello stesso callback della scheda.
- **Multicore**: rack in parallelo su thread realtime nell'Audio Workgroup di CoreAudio (P-core), adattivo: un core solo quando il carico è basso.
- **Plugin pesanti a blocchi** (Alpha Labs De-Feedback, Everworks EverClean...): StageRack misura ogni plugin, distribuisce gli "hop" nei callback meno occupati (spread, anche dal vivo senza click) e tiene sveglio un core solo per chi ne ha bisogno. 16 De-Feedback a 32 campioni: 0 callback persi.
- **Rack** H/V da 8 slot, trim IN, gain, M/S/B, meter, I/O mono/stereo, uscite multiple, rack concatenati, gruppi di latenza A-H.
- **Bus, send e cartelle** stile Ableton (attivabili per sessione), viste per rack stile Pro Tools.
- **Vista Live** per concerto e monitor touch: un rack alla volta con l'editor del plugin dentro, secondo schermo con la panoramica dei rack. Si può spegnere.
- **Automixer** a gain sharing (a gain sharing), gruppi A-D, finestra con i meter.
- **Snapshot** con richiamo MIDI (Program Change, CC), **tap tempo** (fino a 9 tempi, MIDI clock, OSC, rilevamento dall'audio, uscita MIDI/OSC), **mapping MIDI** di qualsiasi controllo (profili MIDImix, nanoKONTROL2).
- **Editing**: selezione multipla, ⌥ = modifica tutti i selezionati, gruppi di modifica, drag & drop di plugin e rack, undo/redo, parametri e meter dei plugin sugli slot.
- **Sicurezza dal vivo**: autosalvataggio e recupero dopo un crash, contatore e log dei dropout, avvisi di sistema (Low Power, temperatura, memoria), plugin isolati in un processo separato (sperimentale), avvio anche con coreaudiod bloccato.
- **Aggiornamenti** dalle release GitHub con verifica della firma e changelog in app.

## Installazione
Scarica lo zip dall'ultima [release](https://github.com/Bio00/StageRack/releases), sposta `StageRack.app` in Applicazioni. L'app è firmata ad-hoc e non notarizzata: la prima volta macOS la blocca, vai in **Impostazioni di Sistema → Privacy e sicurezza** e premi **Apri comunque** (macOS meno recenti: tasto destro → Apri). Consenti l'accesso al microfono quando richiesto.

## Aggiornamenti
All'avvio StageRack controlla GitHub e chiede prima di scaricare (**Download and install** / **Later** / **Skip this version**); manuale da menu StageRack → **Check for Updates...** o SETTINGS. Il pacchetto viene verificato (bundle id, versione, firma) e installato nella stessa cartella, con ritorno alla versione vecchia se qualcosa va storto. **Non aggiornare durante uno spettacolo**: l'audio si ferma qualche secondo.

## Segnalare un problema
**StageRack menu → Report a Problem…** mostra un rapporto breve (versione, Mac, scheda audio, nomi dei plugin, fine del log dei dropout) senza nome utente, nome del computer e percorsi, e ti lascia copiarlo o aprire una issue GitHub. Non parte mai niente da solo: vedi [PRIVACY.md](PRIVACY.md).

## Build
Servono i Command Line Tools e `brew install cmake ninja`.
```bash
git clone --recursive https://github.com/Bio00/StageRack.git
```
```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
```
```bash
cmake --build build
```
L'app è in `build/StageRack_artefacts/Release/StageRack.app`. `scripts/package.sh` crea `dist/StageRack.app` firmata ad-hoc e lo zip. Note per chi sviluppa: [docs/ARCHITETTURA.md](docs/ARCHITETTURA.md).

## Licenza
StageRack usa [JUCE](https://juce.com) (AGPLv3 o commerciale), quindi è rilasciato sotto **GNU AGPLv3** ([`LICENSE`](LICENSE)). CLAP SDK: MIT. Avvisi di terze parti, marchi e assenza di garanzia: [NOTICE.md](NOTICE.md).
