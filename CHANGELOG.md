# Novità di StageRack

Le versioni prima della 0.12.0 sono riassunte in `docs/STORIA-FUNZIONI.md`. Ogni versione ha la sua sezione `## versione — data`. L'app mostra queste note da sola dopo un aggiornamento (e dal menu StageRack → What's New...); `scripts/release.sh` usa la sezione della versione come note della release su GitHub.

## 0.14.5-beta — 2026-12-22

- **Tasto SHOW nella barra in alto** per accendere e spegnere Show mode (al posto di LIGHT/DARK; il tema resta in SETTINGS → Appearance). Spegnerlo dalla barra chiede conferma.
- **Password una volta sola** (facoltativo, SETTINGS → Show mode): un permesso limitato ai quattro comandi di Time Machine e Spotlight, che si può togliere quando vuoi.
- **Touch ID** (facoltativo) per accendere e spegnere Show mode.
- La domanda sul Wi-Fi può ricordare la risposta (**Remember my choice**), modificabile in SETTINGS → Show mode.
- Corretto: spegnendo Show mode mentre stava ancora disattivando Time Machine, poteva restare un falso avviso «left off».
- Pulsante per dare l'Accesso completo al disco, necessario a spegnere i backup automatici di Time Machine.

## 0.14.4-beta — 2026-12-22

- **Show mode: niente più callback in ritardo ogni 30 secondi.** Il controllo periodico di Time Machine e Spotlight poteva fermare l'audio per diversi millisecondi. Ora i comandi vengono avviati senza duplicare la memoria dell'app; lo stesso vale per la misura di latenza dei plugin, la scansione e il controllo aggiornamenti.

## 0.14.3-beta — 2026-12-18

Versione di rifinitura sulla 0.14.2: più margine di CPU con alcuni plugin di analisi e pulizia del segnale a buffer piccoli (16-32 campioni), con più istanze in parallelo. Nessun cambio nel formato delle sessioni.

## 0.14.2-beta — 2026-12-18

Versione di consolidamento: più stabilità dal vivo, strumenti di misura nell'app, un modo semplice per segnalare un problema e la repo ripulita per la pubblicazione. Chi ha la 0.14.1 si aggiorna da solo.

### Motore e stabilità
- **Freno sull'aggiunta di rack**: aggiungere o duplicare rack (anche ⌘D a raffica) con la CPU già quasi piena — carico previsto oltre il 50% del buffer, o drop veri in corso — viene rifiutato con un avviso ("CPU nearly full") invece di far cadere l'audio di tutti i rack. Prova: 150 duplicazioni di fila a 16 campioni sulla scheda del Mac si fermano a ~73 rack.
- **Contatore dei drop a colori**: nel blocco DSP della barra in alto ogni tipo ha il suo colore — **LATE** (rosso: la nostra elaborazione ha superato il buffer), **SKIP** (arancione: CoreAudio ci ha chiamati in ritardo, stallo di scheda o sistema), **Si** (viola: blocco di silenzio mentre si modificavano i rack). Click sulla riga di stato: legenda con i numeri, *Reset counters*, *Show log*.
- **dropouts.log più leggibile**: dei burst si scrivono le prime 3 righe di ogni secondo e un riepilogo del resto; l'intestazione dice data di build, percorso dell'app, workgroup, altre copie di StageRack aperte, ore dall'accensione del Mac.
- **Rete di sicurezza del wake assist**: se un plugin con l'hop nel callback aspetta a lungo per 50 hop di fila, l'assist si accende da solo anche se le sonde non l'avevano deciso.
- **Bypass del rack senza scatto**: il bypass dell'intero rack (tasto IN/BYPASS, MIDI) è ora una dissolvenza di 10 ms invece di un taglio netto; a bypass completo l'uscita è identica bit per bit all'ingresso.
- **2ND STAGERACK**: avviso nella barra in alto se è aperta un'altra copia di StageRack (due copie insieme si dividono scheda e core e falsano tutto).
- **Isolamento dei plugin** (SETTINGS → Features → *Plugin isolation*, spento di default; poi SETTINGS → Performance → *Plugin isolation*): ogni plugin può girare in un processo separato, così un crash del plugin non ferma l'audio degli altri rack. Modalità Off / solo i plugin scelti e quelli instabili / tutti; liste "sempre isolati" e "mai isolati"; riavvio automatico con lo stato salvato e limite di riavvii; log (`isolation.log`); badge ISO / ISO RESTARTING / ISO DOWN sullo slot. Nessuna latenza aggiunta; costa CPU e RAM (vedi manuale).
- **Riavvio automatico dopo un crash**: un piccolo guardiano (lo stesso eseguibile, senza icona nel Dock) rileva la morte anomala dell'app e la riapre da solo con l'ultima sessione (l'Autosave viene ripristinato senza domande) e l'audio acceso. Dopo 3 crash in 2 minuti riapre a **motore fermo**, dopo 6 rinuncia. Uscita normale (⌘Q, kill, Ctrl-C) = nessun riavvio. Impostazioni e log (`crashes.log`) in SETTINGS → *Crash restart*; interruttore in Features.
- **Modalità Show** (*Audio → Show Mode*, ⌘⌥B): niente sleep del Mac, schermo acceso, Time Machine fermato, avviso se Spotlight indicizza, Wi-Fi spento solo dopo conferma e riacceso alla fine. Ogni voce è una casella in SETTINGS → *Show mode*; può partire da sola all'avvio. Interruttore in Features.
- **Batteria di qualità del suono** (`--audio-quality-test`, nessun audio sulle casse): nullità (tutto in bypass = identico bit per bit, latenza 0), continuità (nessun scatto, buco o NaN mentre si duplica, toglie, bypassa, cambia scena o fader) e anello di feedback virtuale.
- **Test prestazioni e latenza dentro l'app** (SETTINGS → Performance → «Performance & latency test…»). Prestazioni: carico della sessione aperta sulla scheda vera, in silenzio, con rumore di prova o con gli ingressi veri; oppure N rack di un plugin in un processo a parte. Risultato: media/mediana/p99/peggiore contro il budget del buffer, callback oltre budget, margine, CPU per thread, rack più pesanti, istogramma, verdetto OK / AL LIMITE / INSUFFICIENTE con il buffer consigliato. Latenza: loopback uscita→cavo→ingresso con rumore, sweep o click, scomposta in latenza del driver, buffer e resto. Cronologia, esportazione testo/JSON, rapporto in `~/Documents/StageRack Reports/`.

### Segnalare un problema
- **menu StageRack → Report a Problem…** (anche da File e da SETTINGS → Updates): mostra un rapporto breve — versione, Mac, scheda audio, nomi dei plugin in uso, fine del log dei dropout, ultimo crash — **con nome utente, nome del computer e percorsi già tolti**, e solo dopo ti lascia copiarlo, salvarlo come zip o aprire una issue GitHub precompilata. Non parte niente da solo: nessuna telemetria. La sessione, le impostazioni e i file audio non sono mai inclusi.
- Dopo una chiusura anomala, all'avvio successivo l'app chiede se vuoi segnalarla.

### Repo
- Licenza e note legali (`LICENSE`, `NOTICE.md`, `PRIVACY.md`, `SECURITY.md`, `CONTRIBUTING.md`), README in inglese e in italiano, storia delle funzioni delle versioni precedenti in `docs/STORIA-FUNZIONI.md`.

## 0.13.0-beta — 2026-12-09

- **Vista Live** (concerto e monitor touch): tasto **LIVE**, **Live Rack View** (un rack alla volta, 8 schede plugin con meter e immagine, editor del plugin dentro la finestra, Touch & Slide) e **Second Screen** con la panoramica dei rack a 8, 12 o 16 strisce. Segue i gruppi di modifica come i rack. Si spegne in SETTINGS → Features → *Live view*.
- **Immagini dei plugin sugli slot** anche per quelli che prima restavano vuoti (molti plugin con editor grafici moderni).
- Corretto un possibile **crash** con Program Change / CC di scena arrivati mentre l'app chiudeva o cambiava sessione.
- Corretto un possibile crash cambiando tema chiaro/scuro.
- Il permesso microfono viene ricontrollato ogni 30 secondi (prima 3): l'avviso **NO MIC ACCESS** può restare fino a 30 secondi dopo aver dato il permesso.

## 0.12.3-beta — 2026-12-02

- **Una sessione con un plugin che crasha all'apertura non fa più crashare l'app ogni volta.** Se StageRack si chiude mentre carica un plugin, al riavvio lo dice e propone di aprire la sessione senza quel plugin e senza gli altri dello stesso pacchetto (es. tutti i plugin AU della stessa shell). Gli slot restano lì con il nome e **NOT LOADED**, la sessione li conserva con le loro impostazioni, e un click sullo slot li riprova. Visto con plugin che crashavano subito dopo un aggiornamento del loro motore di licenze, a ogni apertura della sessione.

## 0.12.2-beta — 2026-11-29

- **Crash all'inserimento di alcuni plugin** : per trovare l'hop StageRack faceva girare ogni plugin subito dopo averlo creato, prima che il plugin avesse finito di prepararsi. Ora la **prima volta** che usi un tipo di plugin lo prova in un processo separato (0,1-2 s, una volta sola): i plugin senza hop non vengono più fatti girare così, e un plugin che crasha nella prova non fa cadere l'app (si inserisce lo stesso).
- Lo spread dei plugin con hop (De-Feedback, EverClean, soothe3…) resta com'era.

## 0.12.1-beta — 2026-11-29

- **Sidechain nella finestra del plugin**: per i plugin che lo hanno, la barra in cima alla finestra sceglie la chiave: un ingresso della scheda (mono o coppia stereo) oppure **l'uscita di un altro rack** (i rack che creerebbero un anello sono in grigio). Salvato con la sessione, annullabile.
- **Tempo per plugin**: nella stessa barra, TEMPO sceglie quale tempo segue quel plugin ("rack" = quello del rack, come prima).
- **ON TOP** in alto a destra di ogni finestra di plugin: la tiene sopra le altre finestre.
- **Una finestra di plugin alla volta**: aprendo un plugin si chiudono le finestre degli altri (non quelle ON TOP). Si spegne in SETTINGS → Appearance.
- **Export Logs...** (menu File, menu StageRack, SETTINGS → Updates): uno zip con log dei dropout, impostazioni, lista plugin, sessione, rapporti di crash recenti e riepilogo del sistema, da mandare quando un problema capita su un altro computer.
- **Force multicore** (SETTINGS → DSP threads): i core in più restano sempre accesi invece di accendersi solo quando il lavoro supera il 30% del buffer.
- **Tap tempo, tolleranza Off**: con "Off (tap only)" l'audio non corregge mai il tempo tappato.
- **⇧ sull'ingresso o l'uscita** con più rack selezionati: tutti prendono lo stesso canale (⌥⇧ = canali consecutivi). Prima non funzionava: il tasto veniva letto dopo la chiusura del menu.
- **Dimensione degli slot su più rack**: trascinando la maniglia di uno slot con ⌥ lo stesso slot dei rack selezionati prende la stessa dimensione, con ⇧ la stessa proporzione; ⌥/⇧ + doppio click = tutti alla dimensione di default.
- **Interfaccia molto più leggera con il segnale in movimento** (soprattutto in orizzontale e con l'automixer): quando in un rack cambiavano due zone lontane (meter IN a sinistra e OUT a destra, oppure barra e meter dell'automix), veniva ridisegnato tutto il rack, plugin compresi, 30 volte al secondo. Ora si ridisegnano solo le zone cambiate: 20 rack con meter e automix in movimento, thread dell'interfaccia da ~44% a ~17%, CPU dell'app da 35% a 25% (orizzontale) e da 51% a 26% (verticale).
- **Vista orizzontale**: la rotella sopra i plugin di un rack scorre la lista dei rack (prima faceva scorrere i plugin di lato e i rack sembravano bloccati); i meter dei rack fuori vista non vengono più aggiornati.
- **DSP nella barra in alto**: i testi restano leggibili anche con la finestra stretta.

## 0.12.0-beta — 2026-11-27

- **"BUFFER: USE N" quando la catena non ci sta**: se i plugin di un rack sforano il tempo del buffer più volte in pochi secondi, la barra in alto lo dice in rosso e indica il buffer più piccolo che basta (con margine per scheda e driver); dal menu lo imposti con un click. Gli stalli della scheda o del sistema non contano: lì un buffer più grande non serve. Un minuto pulito toglie l'avviso.
- **Indicatore 1 CORE / N CORES** sopra le barre DSP: dice se il motore sta lavorando su un core o su più. Il lavoro si divide per rack (gli slot di un rack sono in serie): con un solo rack, o con rack leggeri, resta 1 CORE ed è giusto così.
- **De-Feedback + soothe3 nello stesso rack a 16 campioni senza buchi**: plugin con calcoli a periodi diversi (De-Feedback ogni 192 campioni, soothe3 ogni 1024) ora vengono distribuiti in modo che i picchi non coincidano.
- **Microfono**: StageRack chiede il permesso all'avvio; se è negato la barra mostra "NO MIC ACCESS" (prima gli ingressi restavano muti senza avvisi).
- Aprendo una sessione, se questa cambia buffer o frequenza della scheda viene detto.
- Il "core tenuto sveglio" si attiva per un tipo di plugin solo dopo 3 attese lunghe di fila (prima ne bastava una: falsi allarmi e CPU in più).
- **Corretto un crash** all'apertura di una sessione mentre un'altra era caricata.

