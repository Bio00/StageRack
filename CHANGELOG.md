# Novità di StageRack

Ogni versione ha la sua sezione `## versione — data`. L'app mostra queste note da sola dopo un aggiornamento (e dal menu StageRack → What's New...); `scripts/release.sh` usa la sezione della versione come note della release su GitHub.

## 0.13.0-beta — in preparazione

- **Vista Live** (concerto e monitor touch): tasto **LIVE**, **Live Rack View** (un rack alla volta, 8 schede plugin con meter e immagine, editor del plugin dentro la finestra, Touch & Slide) e **Second Screen** con la panoramica dei rack a 8, 12 o 16 strisce. Segue i gruppi di modifica come i rack. Si spegne in SETTINGS → Features → *Live view*.
- **Immagini dei plugin sugli slot** anche per quelli che prima restavano vuoti (FabFilter, Waves, Arturia, soothe…).
- Corretto un possibile **crash** con Program Change / CC di scena arrivati mentre l'app chiudeva o cambiava sessione.
- Corretto un possibile crash cambiando tema chiaro/scuro.
- Il permesso microfono viene ricontrollato ogni 30 secondi (prima 3): l'avviso **NO MIC ACCESS** può restare fino a 30 secondi dopo aver dato il permesso.

## 0.12.3-beta — 2026-12-02

- **Una sessione con un plugin che crasha all'apertura non fa più crashare l'app ogni volta.** Se StageRack si chiude mentre carica un plugin, al riavvio lo dice e propone di aprire la sessione senza quel plugin e senza gli altri dello stesso pacchetto (es. tutti i Waves AU della stessa WaveShell). Gli slot restano lì con il nome e **NOT LOADED**, la sessione li conserva con le loro impostazioni, e un click sullo slot li riprova. Visto con i plugin Waves della WaveShell 17.1 dopo un aggiornamento del Waves License Engine: crash appena caricati, a ogni apertura della sessione.

## 0.12.2-beta — 2026-11-29

- **Crash all'inserimento di alcuni plugin** (es. Shadow Hills Mastering Compressor di Plugin Alliance): per trovare l'hop StageRack faceva girare ogni plugin subito dopo averlo creato, prima che il plugin avesse finito di prepararsi. Ora la **prima volta** che usi un tipo di plugin lo prova in un processo separato (0,1-2 s, una volta sola): i plugin senza hop non vengono più fatti girare così, e un plugin che crasha nella prova non fa cadere l'app (si inserisce lo stesso).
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

## 0.11.4-beta — 2026-11-25

- **Bypass vero: un plugin in bypass non usa CPU.** Prima il bypass di VST3 e AU faceva girare comunque il plugin. Ora sfuma in 10 ms, lascia spegnere la coda e si ferma; alla riaccensione riparte sulla sua fase di hop (attesa massima di un hop) e sfuma di nuovo. Vale anche per i plugin con latenza: in bypass esce il segnale diretto ritardato uguale.
- **Si può spegnere**: SETTINGS → Features → *True bypass* (acceso di serie). Spento, i plugin usano il loro bypass come prima. È un'impostazione di questo Mac: le sessioni non la cambiano.
- **Multicore solo quando serve**: i core in più si accendono quando il lavoro supera il 30% del tempo del buffer. Sessione da 20 rack a 16 campioni: tutto in bypass 42% → 5-6% di CPU, plugin accesi ~50% → ~12%.
- Le modifiche fatte a un plugin mentre è in bypass vengono salvate correttamente in sessioni e snapshot.
- Manuale e misure spostati in `docs/`, README più corto; rimosso codice non più usato.

**Limite noto:** accendendo De-Feedback VST3 quando gli altri sono fermi, il primo calcolo parte a freddo e può costare 1 callback (3 De-Feedback accesi e spenti di continuo a 32 campioni, 60 s: 5-6 in ritardo; col bypass del plugin circa 1000; senza toccare il bypass 0). A 16 campioni con De-Feedback restano ritardi isolati, come nella 0.11.3.

## 0.11.3-beta — 2026-11-23

- **Le istanze di plugin tolte vengono liberate da sole**: quando togli o sostituisci un plugin, l'istanza resta "parcheggiata" per l'undo e ora viene distrutta dopo 10 secondi se nessun passo di undo la usa (al massimo 16 parcheggiate: oltre, si perdono i passi di undo più vecchi). Prima restavano tutte fino alla chiusura della sessione e pesavano su memoria, thread e interfaccia (visto: 87 De-Feedback parcheggiati).
- **Chiusura che non si blocca più**: se un plugin si blocca mentre viene chiuso (successo con De-Feedback AU), dopo 5 secondi StageRack esce comunque, dopo aver salvato. Un aggiornamento in attesa viene installato lo stesso.

## 0.11.2-beta — 2026-11-23

- **Il "core tenuto sveglio" si accende solo se serve**: ogni plugin parte senza e lo ottiene alla prima attesa lunga misurata (ricordato per tipo di plugin). **De-Feedback in versione AU non ne ha bisogno**: con 1 istanza usa circa 6 volte meno CPU del VST3, con 4 circa la metà, stessi callback persi (0). Consiglio: usare De-Feedback AU.
- Gli Audio Unit ricevono il workgroup audio della scheda (API di Apple che JUCE non usa).

## 0.11.1-beta — 2026-11-23

- **Sessioni grandi molto più veloci**: con 128 rack aggiungere un bus o un rack non blocca più l'interfaccia per secondi (4.3 s → 26 ms), e ogni modifica passa da 1.4 s a meno di 20 ms. I rack esistenti non vengono più ricostruiti e i nomi dei canali della scheda sono letti una volta sola.
- I rack che fanno il calcolo pesante (hop) in un callback vengono affidati ai core per primi: picchi un po' più bassi a 16 campioni con molte istanze.

## 0.11.0-beta — 2026-11-23

### StageRack su misura
- **SETTINGS → Features**: spegni le funzioni che non usi (Snapshot, Automixer, Tap tempo, Controller MIDI, Edit group, Bus e send). Spariscono da barra, menu e rack e smettono di agire; le sessioni conservano tutto e riaccendendo torna com'era.
- **Barra in alto personalizzabile**: tasto destro sulla barra → mostra/nascondi ogni blocco, *Customize Top Bar...* per spostarli (anche trascinandoli direttamente nella barra), *Reset Top Bar*.
- Click sulla **scheda audio** nella barra = impostazioni della scheda.

### Più comodo dal vivo
- **Scheda audio con pulsante Apply**: ingresso, uscita, frequenza, buffer e canali si scelgono con calma e si applicano insieme (la scheda si riapre una volta sola, niente attese a ogni click con Dante o sui Mac Intel).
- **Un click su un pomello o un parametro = scrivi il valore** (Invio applica, Esc annulla).
- **Scorrimento dei rack più fluido**: la rotella / due dita scorre sempre i rack e non cambia più i valori dei pomelli sotto il puntatore (Ctrl + rotella = modifica); i rack si ridisegnano dalla cache.
- **Controller MIDI**: il pomello comanda sempre il valore di StageRack (niente più "pick-up" di default, anche nelle sessioni già salvate; si può ancora scegliere nella finestra MIDI).
- Le **scene ora si chiamano Snapshot**, per distinguerle dalle sessioni.
- Tooltip leggibili nel tema scuro.
- **Rack stretti leggibili**: niente pulsante ••• (tasto destro sul rack), nome del rack grande su tutta la riga, nomi dei plugin su due righe, parametri con il nome intero e il valore in grassetto sotto, gain senza "dB" quando non c'è spazio.
- **Send a pomello o a linea** (View → Sends as Knobs, o tasto destro su un send); nei rack stretti un pomello per riga con il valore dentro.
- **Le impostazioni dell'app viaggiano con la sessione**: funzioni attive, scheda audio, barra in alto, stile dei send, tema e layout tornano quando riapri la sessione (una scheda non collegata non viene toccata). Si può spegnere in SETTINGS → Features.
- Le funzioni spente in Features non lavorano più nemmeno in sottofondo (rilevatori dell'automixer e del tempo, OSC, gruppi): app più leggera.
- **Plugin appena inseriti in miniview**: l'immagine dell'editor se lo slot è abbastanza grande, altrimenti il nome del plugin in grande (si cambia come prima in parametri o meter). Scelta di default in SETTINGS → Appearance.
- **Parametri e meter sul rack senza che il menu si chiuda**: tasto destro sul plugin → *Parameters on rack* / *Meters on rack* (nuovo), accendi e spegni quanti vuoi in un colpo.
- **Tap tempo (T) anche con la finestra di un plugin in primo piano.**
- **IN e OUT insieme**: scegliendo un ingresso l'uscita diventa lo stesso numero e tipo (IN 5 mono → OUT 5 mono). I rack nuovi sono mono, sul prossimo ingresso libero. Si spegne in SETTINGS → Appearance.
- **Uscite multiple dal menu OUT**: ⌘-click su una voce aggiunge o toglie un'uscita e il menu resta aperto per sceglierne altre (promemoria in fondo al menu); niente più sottomenu.
- **Scheda audio**: scegliendo una scheda nuova si attivano tutti i suoi canali; canali di ingresso e uscita affiancati, con lo scorrimento dentro il riquadro (niente più pagina lunghissima per arrivare alle uscite).
- **SETTINGS → Appearance** raccoglie tutte le personalizzazioni: tema, rack colorati, TAP flash, verticale/orizzontale, lista snapshot, barra in alto, send a pomello/linea, vista dei plugin nuovi, OUT che segue IN.

## 0.10.0-beta — 2026-11-18

### Più leggera e reattiva
- **Interfaccia molto più leggera**: con una sessione di 20 rack la CPU di StageRack scende da ~135% a ~63%, il thread dell'interfaccia dal 95% al 9% (la navigazione non si blocca più). Con 0 rack da ~15% a ~5%. Meter, testi e CPU degli slot si ridisegnano solo quando cambia qualcosa.

### Audio più solido
- **Niente blocchi muti quando modifichi la sessione dal vivo**: aggiungere o togliere rack, cambiare uscite o send dei bus non può più far saltare un blocco audio (il grafo si prepara a parte e si scambia in un istante).
- Il contatore dei dropout conta anche i blocchi di un singolo rack saltati (prima invisibili).
- Provato con le sessioni vere per minuti di azioni da concerto (scene, fader, parametri, rack aggiunti e tolti): 0 dropout a 32 e 16 campioni.

### Plugin isolati (sperimentale, spento di base)
- **SETTINGS → Performance → Plugin isolation**: ogni plugin gira in un processo suo. Se crasha, solo il suo slot passa il suono pulito e il plugin si riavvia da solo con le sue impostazioni; il resto dell'audio continua. Nessuna latenza aggiunta. Negli slot compare **ISO**.
- **Costa molta CPU** (circa 5% di un core in più per plugin, picchi raddoppiati): da usare solo per un plugin che crasha spesso. La finestra del plugin si apre a parte; niente MIDI verso i plugin isolati.

### Impostazioni
- **Finestra SETTINGS rifatta**: sezioni a sinistra (Audio device, Performance, MIDI, Appearance, Updates), ogni pagina scorre e la finestra non esce più dallo schermo. Si ridimensiona e ricorda l'ultima sezione aperta.

## 0.9.1-beta — 2026-11-17

### Rack
- **Tendine di più rack insieme**: trascinando un divisore (IN, send, OUT) con **⌥** i rack selezionati prendono la stessa misura, con **⇧** si spostano della stessa quantità. ⌥/⇧ + doppio click = tutti automatici.

## 0.9.0-beta — 2026-11-17

### Controller MIDI
- **MIDI MAP stile Ableton** (⌘M): clicca un controllo e muovi il controller. Gain, IN, mute/solo/bypass, send, plugin on/off, parametri dei plugin (anche toccandoli nella loro finestra), MUTE ALL, automix, scene, tap tempo, banco, shift.
- **Finestra MIDI** (⌘⌥M): limiti min/max (anche invertiti), modo (toggle, momentaneo, encoder relativi...), pick-up dei fader senza salti, LED, livello SHIFT, monitor, preset e mappa di default.
- **LED che seguono la funzione** (mute, solo, bypass, banco, scene...), anche quando cambi le cose col mouse.
- **Banco di rack** per controller a 8 strisce, rack controllati evidenziati.
- **Akai MIDImix**: QUICK SETUP pronto (fader, manopole, mute, SOLO+mute = solo, rec = bypass, bank). Korg nanoKONTROL2 riconosciuto.

### Plugin e rack
- **Parametri in sync** (es. Arturia **Delay TAPE-201**: tempo in ms o 1/8, 1/4.t...): il plugin ha due parametri distinti e in sync ignora quello in ms. Ora la riga sul rack e il controller MIDI muovono sempre quello in uso; la finestra MIDI mostra quale ("now ... Sync").
- **Send nei rack stretti**: manopoline invece delle barre.

## 0.8.3-beta — 2026-11-17

### Stabilità
- **Corretto un crash con molte istanze di De-Feedback** (e alle accensioni di EverClean): l'app spostava gli hop creando un'istanza gemella e, se non serviva, la distruggeva mentre il plugin stava ancora calcolando. Con 12 De-Feedback a 16 campioni crashava in pochi secondi; ora no.
- **Contatore dei dropout** nella barra in alto, sotto i meter DSP: verde "0 dropouts", rosso con il numero e da quanto tempo. Conta anche i callback saltati da CoreAudio. Clic per azzerarlo o aprire `dropouts.log`, che registra ora, tipo e rack più pesante di ogni dropout.
- **Avvisi**: Risparmio energetico attivo, Mac surriscaldato, memoria in esaurimento (rallentano l'audio).
- Mentre StageRack è aperto, macOS non mette in pausa l'app (App Nap) e non manda il Mac in stop.

## 0.8.2-beta — 2026-11-17

### Correzioni
- **Menu OUT del rack**: dopo averlo aperto e chiuso un paio di volte non si riapriva più. Ora si apre sempre.
- **"⚠ CPU spikes" non sposta più il rack**: quando compariva il rack si accorciava e tutto si muoveva. Ora l'avviso entra nello spazio che c'è già (in forma corta se serve) e gli altri badge restano fermi.

## 0.8.1-beta — 2026-11-17

### Comandi
- **⌥-click = valore di default** su qualsiasi controllo: gain, IN, send (→ off), parametri dei plugin sugli slot, Weight dell'automixer. Premi e rilascia senza muovere; sui rack selezionati vale per tutti. ⌥-trascina resta "tutti i rack selezionati".
- **⌘ mentre trascini = regolazione fine** (5× più lenta) su tutti questi controlli, anche premuto o lasciato a metà trascinamento senza salti (⇧ continua a funzionare).
- **Dimensione di più rack insieme**: trascinando il bordo con **⌥** i rack selezionati prendono la stessa dimensione, con **⇧** cambiano della stessa quantità.

### Altro
- **SETTINGS → Changelog**: la storia completa delle versioni.
- Corretto: all'avvio il Dock mostrava una **seconda icona di StageRack** tra le app recenti (era il processo che controlla CoreAudio; anche scanner e probe delle latenze ora girano in background).

## 0.8.0-beta — 2026-11-17

### Tap tempo
- **Tempo master + fino a 8 tempi aggiuntivi**: pulsante del tempo nella barra in alto (nome, BPM, luce che segue la battuta), finestra Tempo (⌘T) e menu destro. I tempi nuovi seguono il master con un rapporto (×2, ÷2…) finché non li tappi tu.
- **Sorgenti**: tap col mouse o con la tastiera, **beat tracking dall'audio** (ingresso della scheda o un punto di un rack: prima dei plugin, dopo i plugin, dopo il fader), **MIDI clock** in ingresso, **OSC**.
- **Il tap vince sull'audio**: dopo un tuo tap l'audio corregge solo se è entro la tolleranza (±% regolabile); se dissente lo ignora, e se vuoi torna a seguirlo dopo N secondi.
- **I plugin si sincronizzano** al tempo del loro rack (delay, modulazioni): menu del rack → Tempo.
- **Uscita del tempo** (pulsante SEND): nota o CC MIDI a ogni battuta o a ogni tuo tap, MIDI clock, messaggi OSC (battuta e BPM) per luci e video.
- **OSC in ingresso** (porta 8000 di base, spento finché non lo accendi): `/stagerack/tap`, `/stagerack/bpm`, ×2/÷2…, oppure "impara" l'indirizzo che manda il tuo controller.
- **Lampeggio del tempo** regolabile in SETTINGS → TAP beat flash (da Off a Full).

### Bus, send e cartelle (stile Ableton)
- **Si accendono per sessione**: menu Rack → **Buses and Sends**. Spenti, la sessione suona esattamente come prima.
- **Bus A–H**: rack il cui ingresso è la somma di quello che gli mandano gli altri (rientri effetti, sottogruppi, master bus). Tasto destro su + ADD RACK → Add Bus, oppure ⌘⇧B.
- **Send** pre o post fader da ogni rack verso ogni bus, a manopole o a barre; le destinazioni che chiuderebbero un anello non compaiono.
- **Uscita verso un bus** (menu OUT → To bus) e **uscite multiple**: un rack può andare a più uscite della scheda e a più bus insieme (OUT → Additional outputs, oppure ⌃-click).
- **Cartelle** (⌘G): raggruppano rack sotto un bus, si chiudono e si aprono col triangolo, anche una dentro l'altra.
- Sempre **latenza zero**: tutto nello stesso callback. De-Feedback su un master bus con 8–12 tracce De-Feedback a 32 campioni: 0 callback persi.

### Vista e rack
- **VIEW** nella barra in alto: scegli quali sezioni mostrare in tutti i rack (I/O, ingresso, inserti, send, info) e quali bus nei send. Ogni rack può avere la sua vista (••• → Rack View).
- **Sezioni ridimensionabili** per rack: trascina i divisori fra inserti, send, ingresso e uscita. IN e OUT abbastanza grandi diventano **fader verticali** con scala in dB.
- **Gruppi di modifica** nella loro finestra (pulsante GROUPS, menu Rack → Edit Groups...).
- **Nuova icona** dell'app.

### Correzioni
- **Meter rossi bloccati**: un blocco con valori non validi (inf/NaN) dalla scheda o da un plugin ora viene azzerato invece di bloccare meter e audio del rack.
- **Finestra bloccata per minuti** con coreaudiod lento (Dante, dopo una chiusura brusca): la barra in alto non interroga più la scheda a ogni ridisegno.
- **Solo**: ora si sentono anche i rack collegati a valle (catene "From rack", bus).

## 0.7.0-beta — 2026-11-16

### Novità
- **Annulla / Ripeti (⌘Z / ⌘⇧Z)**: rack, plugin, I/O, gain, mute, gruppi, scene. L'annullamento non ricarica i plugin: le istanze tornano al loro posto all'istante.
- **Barra dei menu macOS** (File, Edit, Rack, Scene, Audio, View) con tutte le scorciatoie.
- **Gain In**: manopola IN all'inizio del rack (−24…+24 dB, prima dei plugin), con il meter d'ingresso accanto.
- **MUTE ALL**: mute generale di tutte le uscite (⌘⇧M), lampeggia quando è attivo.
- **Edit group stile Pro Tools** (menu ••• → Edit group, A–H): i rack del gruppo seguono gain (in relativo), M/S/B, on/off e parametri dei plugin, anche se mossi nella finestra del plugin, e l'inserimento/rimozione dei plugin. Un gruppo non cambia mai IN/OUT. Un rack in un gruppo attivo è incorniciato nel colore del gruppo. Click sul badge o sulle lettere A–H in alto per sospenderlo; ⌘⇧G per tutti.
- **⇧ come ⌥** sui rack selezionati: inserisci, togli e accendi/spegni i plugin su tutti in un colpo.
- **Rack colorati**: tutto il rack prende la tinta del suo colore. Ci sono 12 colori più Custom; per tornare ai rack grigi usa View → Tinted Racks.
- **Più rack in un colpo**: tasto destro su + ADD RACK, con ingressi consecutivi.
- **Barra in alto riorganizzata per funzione** (sessione, scene, live, audio, vista); resta tutta visibile anche con la finestra stretta.
- **Rack stretti leggibili**: layout ridotto con testi abbreviati.
- **Click a vuoto** fuori dai rack per togliere la selezione.

### Sicurezza dal vivo
- **La scheda audio resta quella scelta**: se sparisce (Dante fermato, USB staccata) StageRack non passa da solo ad altoparlanti e microfono del Mac. In alto compare "Waiting for…", e quando la scheda torna viene riaperta da sola. Altoparlanti e microfono integrati si usano solo se li scegli tu.

### Correzioni
- **Pro-Q 4 (CLAP)**: dopo aver toccato un parametro non mostra più la vista generica al posto della sua interfaccia.
- **I/O consecutivi (⌥⇧)**: ora funzionano con rack mono e stereo mescolati.
- **Rack stereo su una scheda con un solo ingresso** (per esempio il microfono del Mac): il meter e l'audio adesso funzionano.
- **Impostazioni**: il pulsante si chiama SETTINGS e nella finestra l'ingresso viene prima dell'uscita.

## 0.6.0-beta — 2026-11-16

**Novità: EverClean ottimizzato come De-Feedback, e controllo continuo degli hop.**

- **EverClean (Everworks)** ora è ottimizzato come De-Feedback. Quando lo inserisci da StageRack, *Active* viene acceso da solo (di base il plugin si carica spento e non fa nulla); poi il suo calcolo pesante, ogni 192 campioni, viene distribuito fra i callback come per De-Feedback. Latenza sempre 0. Sessioni, copie e scene mantengono lo stato salvato.
- **Controllo continuo degli hop**: durante lo show StageRack guarda dove ogni plugin "a blocchi" fa davvero il suo lavoro pesante. Se lo accendi dopo, lo togli dal bypass o richiami una scena e più istanze finiscono nello stesso callback, le ri-distribuisce **dal vivo, senza click** (stesso passaggio del Re-spread). Prova: 8 EverClean accesi tutti insieme si riordinano in ~13 s, senza callback persi durante il passaggio.
- **Core wake assist più intelligente**: si attiva solo per i plugin che durante il calcolo aspettano un loro thread interno (De-Feedback). Con EverClean non serve, quindi non consuma CPU.
- **Correzione**: il Re-spread dal vivo metteva il plugin nuovo 2 callback prima della posizione scelta. Ora va esattamente dove deve.

### Misure con audio reale (M4 Pro, parlato, un canale diverso per rack)
| | 32 campioni | 16 campioni |
|---|---|---|
| De-Feedback | 0 callback persi fino a 16 istanze | 0 persi fino a 12 istanze |
| EverClean | 0 callback persi fino a 16 istanze, **15-85% di CPU in meno** | 1-2 istanze al limite (qualche click), da 4 in su no |

EverClean calcola ogni blocco in un solo thread (~0.3 ms): a 16 campioni (budget 0.33 ms) non ci sta. **Con EverClean usa 32 campioni o più.** Tabelle complete in docs/MISURE.md.

## 0.5.2-beta — 2026-11-16

**Fix: crash all'uscita.**

- **Uscendo con la finestra a schermo intero StageRack crashava sempre** (macOS "chiusura inaspettata"), e le impostazioni cambiate in quella sessione non venivano salvate. Corretto.
- **Uscita sicura con i plugin di terze parti**: all'uscita StageRack ora salva impostazioni, lista plugin e latenze, ferma l'audio, distrugge i plugin e termina subito. Prima, se un plugin aveva danneggiato la memoria, il crash poteva arrivare durante la pulizia finale (visto con sessioni con UA/PACE, Black Rooster, Plugin Alliance, EverClean).
- Nessun cambiamento all'audio, alla latenza o alle sessioni.

## 0.5.1-beta — 2026-11-11

**Fix: StageRack non si apriva quando `coreaudiod` non risponde.**

Un driver audio appena installato può tenere `coreaudiod` bloccato al 100% di CPU: la prima chiamata CoreAudio non ritornava mai e l'app restava appesa prima di mostrare la finestra.

- La prima chiamata a CoreAudio ora la fa un processo figlio: l'app non si blocca più.
- Se CoreAudio non risponde entro 1.5 s la finestra si apre comunque con l'avviso "Waiting for CoreAudio"; device e ultima sessione si aprono da soli appena risponde.
- Mentre aspetta, il device salvato non viene cancellato e AUDIO/DSP spiega cosa succede.
- Rimedio se dura: togliere il driver che blocca oppure `sudo killall coreaudiod`.

## 0.5.0-beta — 2026-11-11

Quinta beta di **StageRack**: **automixer integrato stile Dugan**, a latenza zero.

### Novità
- **Automixer (gain sharing)** per microfoni di parlato: conferenze, culto, teatro, panel. Ogni microfono del gruppo riceve la sua quota del guadagno totale: chi parla sale a 0 dB, gli altri scendono; nelle pause la sala resta al livello di un solo microfono aperto. Niente gate, niente soglie, niente tempi di attacco.
- **Come si usa**: menu del rack (••• o tasto destro) → **Automix** → Group A-D, per tutti i rack selezionati. Pulsante **AUTOMIX** nella barra in alto = on/off di tutti i gruppi. **Weight** per microfono (+6 … −20 dB). Si salva nella sessione e nelle scene.
- **Meter**: colonna **AM** su ogni rack (guadagno dell'automix, nel colore del gruppo) e finestra **AM METERS** con una striscia per microfono: ingresso, guadagno, weight, gruppo, mute.
- **Quando parlano in più**: *Share (Dugan)*, il guadagno si divide come nel Dugan (predefinito); *Soft*; *Open*, ogni persona che parla resta aperta. Con una persona sola e nelle pause tutte e tre si comportano come il Dugan.
- **Rilevatore**: ascolta solo la banda voce (rientri di basse e ronzii non prendono la parola), misura dopo il fader come Dugan Speech nelle console Waves, e chiude in circa 0,2 s un microfono che smette di parlare.
- **Latenza zero, CPU trascurabile**: il guadagno si applica dove i rack vengono sommati nelle uscite; circa 3 µs per callback con 32 rack.

### Confronto misurato
Scena parlata di 41 s con 4 voci, rientri tra microfoni e rumore di sala, fatta passare nel nostro automixer, in **Dugan Speech dentro SuperRack Performer** (via loopback) e in Everworks QUORUM:

| | StageRack (Share) | Dugan Speech | QUORUM |
|---|---|---|---|
| Parole abbassate con una persona sola | 0,1 % | 0,6 % | 0,2 % |
| Miglioramento parlato / (rientri + rumore) | 12,3 dB | 11,5 dB | 11,5 dB |
| Primi 20 ms di ogni frase | −4,2 dB | −5,3 dB | −7,1 dB |

Il nostro in modalità Share si comporta come il Dugan vero (che anche lui divide il guadagno quando parlano in due). Le voci di prova sono sintetiche: **provalo con i tuoi microfoni prima di uno spettacolo**. Tabella completa nel manuale (docs/MANUALE.md).

## 0.4.0-beta — 2026-11-11

Quarta beta di **StageRack**: **niente più distruzione di plugin durante lo show**.

### Novità
- **Istanze parcheggiate**: a sessione aperta, i plugin che togli non vengono più distrutti. Vale quando rimuovi o sostituisci un plugin, cancelli un rack, o fai il Re-spread (che scarta il gemello vecchio). Le istanze tolte vengono **parcheggiate**: restano in memoria ma fuori dall'audio, e vengono liberate solo quando chiudi o cambi sessione, o all'uscita. Il loro numero compare accanto allo stato del Re-spread (AUDIO/DSP).
- **Costo**: latenza zero, CPU zero nel callback audio. Misurato: 12 istanze De-Feedback parcheggiate = 0,34% di un core in totale, fuori dal thread audio, e circa 4,5 MB di RAM ciascuna.
- Nuovo test diagnostico `--stress-lifecycle`: crea e distrugge istanze mentre altre elaborano audio, anche con Guard Malloc.

### Perché: Alpha Labs De-Feedback 1.1.4
Uno dei crash rari di De-Feedback (corruzione di memoria) è avvenuto mentre un'istanza veniva distrutta durante il Re-spread, con le altre in funzione. Ora durante lo show questo non succede più. Resta possibile, raramente, il crash alla **creazione** di un'istanza: carica i De-Feedback prima di andare live. In ogni caso l'autosalvataggio protegge il lavoro.

## 0.3.0-beta — 2026-11-08

Terza beta di **StageRack**: **autosalvataggio e recupero dopo un crash**.

### Novità
- **Autosalvataggio**: ogni 15 s, se la sessione è cambiata, StageRack ne salva una copia completa (rack, scene, stato dei plugin) in `~/Library/Application Support/StageRack/Autosave.stagerack`. Il tuo file `.stagerack` non viene toccato; nulla viene scritto mentre i plugin si caricano. Nessun effetto sull'audio.
- **Recupero dopo un crash**: se StageRack non si è chiuso normalmente, al riavvio chiede — prima di caricare i plugin — **Restore** (la sessione torna com'era, segnata come non salvata) oppure **Open last saved** (l'autosalvataggio resta da parte come `Autosave (not restored).stagerack`).

### Nota su Alpha Labs De-Feedback 1.1.4
Raramente l'app può chiudersi mentre si **aggiunge** un'istanza di De-Feedback quando altre sono già caricate (corruzione di memoria dentro l'inizializzazione del plugin, vista anche in test senza il resto di StageRack): è un problema del plugin. Consiglio: carica tutti i De-Feedback prima di andare live. Ora, se succede, non si perde il lavoro.

## 0.2.0-beta — 2026-11-08

Seconda beta di **StageRack**: arrivano gli **aggiornamenti automatici**.

### Novità
- **Aggiornamenti da GitHub**: all'avvio StageRack controlla se c'è una versione nuova e chiede se scaricarla e installarla (Download and install / Later / Skip this version). Controllo manuale dal menu StageRack → Check for Updates..., oppure AUDIO / DSP → Check now; lì si può anche disattivare il controllo all'avvio.
- Il download viene verificato (app, versione, firma) prima di installare. L'installazione chiede di salvare la sessione, sostituisce l'app nella stessa cartella e la riapre. L'audio si ferma per qualche secondo: non farlo durante uno spettacolo.

## 0.1.0-beta — 2026-11-08

Prima beta pubblica di **StageRack**, host di plugin per l'audio dal vivo.

### Novità di questa beta
- **⌥ (Alt) = modifica tutti i rack selezionati**: gain (⌥⇧ relativo), M/S/B, IN/OUT (⌥⇧ o ⌥⌘ = canali consecutivi dal canale scelto), accensione, vista e parametri dello stesso plugin.
- Corretto: con canali disattivati nel setup della scheda audio, gli I/O dei rack finivano sul canale sbagliato.

### Punti chiave
- Zero latenza aggiunta dal processing, multicore con Audio Workgroup di CoreAudio.
- Distribuzione automatica dei picchi di plugin a blocchi interni (es. Alpha Labs De-Feedback): 12 istanze a 32 campioni senza callback persi su M4 Pro.
- Scene con MIDI Program Change, rack concatenati, gruppi di compensazione della latenza, AU / VST3 / CLAP / LV2.
