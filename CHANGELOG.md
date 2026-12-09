# Novità di StageRack

Ogni versione ha la sua sezione `## versione — data`. L'app mostra queste note da sola dopo un aggiornamento (e dal menu StageRack → What's New...); `scripts/release.sh` usa la sezione della versione come note della release su GitHub.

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

