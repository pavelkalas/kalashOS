# KalashOS Enterprise Edition

Malý operační systém ve stylu MS-DOS pro x86 PC. Bootuje z vlastního zavaděče,
běží v 32bitovém chráněném režimu v rozlišení 1200×900 (150×56 znaků) a ukládá
soubory na skutečný disk FAT16. Na kartě bez Bochs VBE zůstane v textovém režimu 80×25.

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
| Editor | F2 uložit, F3 hledat, F5 uložit jako, F6 návod a příklady, F9 spustit skript, Shift+šipky označení, Ctrl+C/X/V, Esc konec |
| Commander | Tab panel, Enter otevřít nebo spustit skript, F3 číst, F4 upravit, F5 kopie, F6 přesun, F7 adresář, F8 smazat, F9 nový soubor |
| Všude | F12 klávesnice CZ/US |

Příkazy: `DIR CD MD RD COPY XCOPY MOVE REN DEL DELTREE TYPE MORE EDIT TOUCH FIND
TREE ATTRIB ECHO CLS COLOR DATE TIME KEYB MEM VOL VER KC PAUSE CALL RUN SYSMON LOG
USER PASSWD LOCK ABOUT REBOOT EXIT`.
Podrobnosti vypíše `HELP příkaz`. Fungují masky (`*.TXT`), přesměrování (`>`, `>>`, `| MORE`)
a dávky `.BAT` s parametry `%1`–`%9`; po startu se spustí `AUTOEXEC.BAT`.

## Skripty KalashScript (.KS)

Spuštění: `RUN skript`, jen jméno skriptu, Enter v Commanderu nebo F9 v editoru
(při chybě skočí na její řádek). Přehled jazyka vypíše `RUN` bez parametrů,
ukázky jsou v `\SKRIPTY` (`AHOJ`, `HADEJ`, `HAD`, `ZALOHA`).

    func soucet(a, b) { return a + b }

    jmeno = input("Jméno: ")
    for i = 1 to 3 { print(i, "Ahoj " + jmeno) }
    for f in files("*.TXT") {
        if size(f) > 1000 { print(f, "je velký") }
    }
    write("VYSLEDEK.TXT", "součet: " + soucet(2, 3))
    run("DIR /W")

Hodnoty jsou celá čísla (32 bitů), texty, pole a `null`. Pole se předávají odkazem.
Proměnná poprvé přiřazená ve funkci je místní, pokud stejnojmenná globální neexistuje;
`let x = ...` vytvoří místní vždy. Ctrl+C skript přeruší.

V editoru (i z Commanderu) otevře F6 vpravo návod: seznam všech funkcí a příkazů
s parametry a příklady. Stojí-li kurzor na názvu funkce, otevře se rovnou u ní.
Enter vloží příklad do textu, Tab přepne zpět do editoru, F6 návod zavře.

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
    kernel/video.c     obraz 1200x900 / VGA text, blikání, česká písmena, terminál
    kernel/kbd.c       klávesnice PS/2
    kernel/ata.c       disk ATA PIO
    kernel/fat.c       FAT16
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

Názvy souborů 8.3, jeden disk (primární ATA master), BIOS/legacy boot.
Programy `.COM` a `.EXE` pro MS-DOS spustit nejdou.
