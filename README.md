# KalashOS Enterprise Edition

Malý operační systém ve stylu MS-DOS pro x86 PC. Bootuje z vlastního zavaděče,
běží v 32bitovém chráněném režimu v rozlišení 1024×768 (128×48 znaků), ukládá
soubory na skutečný disk FAT16 a umí na internet (ping, http i https). Na kartě bez Bochs VBE zůstane v textovém režimu 80×25.

## Spuštění

Ve Windows stačí `run.bat`. Ve WSL/Linuxu:

    apt install nasm gcc make binutils dosfstools mtools qemu-system-x86 qemu-system-gui python3
    make run        # sestaví a spustí v QEMU
    make test       # automatický test v QEMU
    make samples    # doplní ukázkové skripty na existující disk (KalashOS nesmí běžet)
    make newdisk    # nový prázdný disk (SMAŽE soubory uložené v KalashOS)

Disk je soubor `kalashos.img`. Nový build v něm vymění jen zavaděč a kernel,
uložené soubory zůstanou.

## Ovládání

| Kde | Klávesy |
|---|---|
| Terminál | F1 nápověda, F2 Kalash Commander, F3 poslední příkaz, F4 editor, F5 monitor systému, Tab doplnění, ↑↓ historie, PgUp předchozí výpis |
| Editor | F2 uložit, F3 hledat, F5 uložit jako, F6 návod a příklady, F7 terminál dole, F9 spustit skript v terminálu dole, Shift+F9 přes celou obrazovku, Shift+šipky označení, Ctrl+C/X/V, Esc konec |
| Commander | Tab panel, Enter otevřít nebo spustit skript, F3 číst, F4 upravit, F5 kopie, F6 přesun, F7 adresář, F8 smazat, F9 nový soubor |
| Všude | F12 klávesnice CZ/US |

Příkazy: `DIR CD MD RD COPY XCOPY MOVE REN DEL DELTREE TYPE MORE EDIT TOUCH FIND
TREE ATTRIB ECHO CLS COLOR DATE TIME KEYB MEM VOL VER KC PAUSE CALL RUN SYSMON LOG
USER PASSWD LOCK ABOUT NET PING NSLOOKUP GET REBOOT EXIT`.
Podrobnosti vypíše `HELP příkaz`. Fungují masky (`*.TXT`), přesměrování (`>`, `>>`, `| MORE`)
a dávky `.BAT` s parametry `%1`–`%9`; po startu se spustí `AUTOEXEC.BAT`.

## Skripty KalashScript (.KS)

Spuštění: `RUN skript`, jen jméno skriptu, Enter v Commanderu nebo F9 v editoru
(při chybě skočí na její řádek). Přehled jazyka vypíše `RUN` bez parametrů,
ukázky jsou v `\SKRIPTY` (`AHOJ`, `HADEJ`, `HAD`, `PISKVOR`, `UKOLY`, `HODINY`, `SIT`, `ZALOHA`).

F9 v editoru otevře dole terminál a skript v něm běží, text zůstává nahoře. Když skript
čeká na `input()` nebo `key()`, klávesnice patří terminálu a jeho nadpis zezelená.

    func soucet(a, b) { return a + b }

    jmeno = input("Jméno: ")
    for i = 1 to 3 { print(i, "Ahoj " + jmeno) }
    for f in files("*.TXT") {
        if size(f) > 1000 { print(f, "je velký") }
    }
    write("VYSLEDEK.TXT", "součet: " + soucet(2, 3))
    run("DIR /W")

    clovek = {jmeno: "Eva", vek: 30}
    clovek.vek += 1
    try {
        data = json_parse(http_get("https://example.com/data.json"))
        download("https://example.com/obr.png", "OBR.PNG")
    } catch chyba {
        print("nejde to:", chyba)
    }

Hodnoty jsou celá čísla (32 bitů), texty, pole, mapy a `null`. Pole a mapy se předávají odkazem.
Proměnná poprvé přiřazená ve funkci je místní, pokud stejnojmenná globální neexistuje;
`let x = ...` vytvoří místní vždy. Ctrl+C skript přeruší.

V editoru (i z Commanderu) otevře F6 vpravo návod: seznam všech funkcí a příkazů
s parametry a příklady. Stojí-li kurzor na názvu funkce, otevře se rovnou u ní.
Enter vloží příklad do textu, Tab přepne zpět do editoru, F6 návod zavře.

## Síť

Podporovaná je karta Intel e1000, kterou `make run` nastaví v QEMU. Adresa se získá přes DHCP
při prvním použití.

| Příkaz | Co dělá |
|---|---|
| `NET` | adresa, brána, DNS, přenesená data; `/R` vyžádá adresu znovu |
| `PING server [počet]` | odezva |
| `NSLOOKUP server` | dotaz na DNS |
| `GET url [soubor]` | stažení přes http nebo https; `/S` jen zobrazit, `/Y` přepsat bez ptaní |

Https ověřuje certifikát proti 112 kořenům z balíku Mozilla, jméno serveru i platnost, takže
musí sedět datum v systému. `GET /K` ověření vypne, pak ale nic nezaručuje, s kým mluvíte.
Umí TLS 1.0 až 1.2, server vyžadující TLS 1.3 odmítne. Ve WSL potřebuje ping ven
z QEMU povolení `net.ipv4.ping_group_range`, `make run` ho pod rootem nastaví sám
(platí do restartu WSL).

## Účty a protokol

`USER ADD jméno` založí účet a od té chvíle se při startu vyžaduje přihlášení; `LOCK`
stanici zamkne. Hesla jsou uložená jako solený SHA-256 (4096 kol). Chrání to jen
konzoli: disk šifrovaný není a kdo má přístup k `kalashos.img`, soubory přečte.
Změny souborů, přihlášení a starty se zapisují do `\SYSTEM\EVENTS.LOG` (příkaz `LOG`).

## Soubory mezi Windows/Linuxem a KalashOS

Při vypnutém systému přes mtools (texty jsou v kódování CP852):

    mdir  -i kalashos.img ::
    mcopy -i kalashos.img ::/README.TXT .
    mcopy -i kalashos.img soubor.txt ::/

## Struktura

    boot/boot.asm      zavaděč (BIOS LBA -> protected mode)
    kernel/cpu.c       přerušení, časovač, RTC, vypnutí
    kernel/video.c     obraz 1024x768 / VGA text, blikání, česká písmena, terminál
    kernel/kbd.c       klávesnice PS/2
    kernel/ata.c       disk ATA PIO
    kernel/fat.c       FAT16
    kernel/net.c       karta e1000, ARP, IP, ICMP, UDP, DHCP, DNS, TCP
    kernel/http.c      HTTP/1.1, HTTPS, stahování
    kernel/cacerts.inc kořenové certifikáty (vygenerováno nástrojem brssl)
    third_party/       knihovna BearSSL (licence MIT)
    kernel/ui.c        hlavička, patička, dialogy, rolování dlouhých textů
    kernel/shell.c     příkazový řádek
    kernel/edit.c      editor
    kernel/kc.c        Kalash Commander
    kernel/script.c    KalashScript
    kernel/ksdoc.c     návod ke KalashScriptu (příklady z něj spouští i test)
    kernel/sysmon.c    monitor systému
    kernel/auth.c      účty a přihlášení
    kernel/log.c       protokol událostí
    disk/              výchozí obsah disku C:

## Omezení

IPv4, jedno TCP spojení najednou, jen celá čísla ve skriptech. Názvy souborů 8.3, jeden disk (primární ATA master), BIOS/legacy boot.
Programy `.COM` a `.EXE` pro MS-DOS spustit nejdou.
