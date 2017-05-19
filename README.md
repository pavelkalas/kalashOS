# KalashOS

Malý operační systém ve stylu MS-DOS pro x86 PC. Bootuje z vlastního zavaděče,
běží v 32bitovém chráněném režimu ve volitelném rozlišení (výchozí 1024×768, 128×48 znaků), ukládá
soubory na skutečný disk (FAT16 a FAT32), umí na internet (ping, http i https), má vlastní HTTP server a uživatele s právy. Na kartě bez Bochs VBE použije VESA BIOS, a když ani to nejde, textový režim 80×25.

## Spuštění

Ve Windows stačí `run.bat`. Ve WSL/Linuxu:

    apt install nasm gcc make binutils dosfstools mtools qemu-system-x86 qemu-system-gui python3 ovmf fdisk
    make run        # sestaví a spustí v QEMU
    make test       # automatický test v QEMU
    make samples    # doplní ukázkové skripty na existující disk (KalashOS nesmí běžet)
    make usb        # kalashos-usb.img, instalační obraz na flashku
    make iso        # kalashos.iso, instalační CD (ve Windows isogen.bat)
    make update     # update/kalashos.upd, podepsaný balíček pro příkaz UPDATE (ve Windows updgen.bat)
    make newdisk    # nový prázdný disk (SMAŽE soubory uložené v KalashOS)

Disk je soubor `kalashos.img`. Nový build v něm vymění jen zavaděč a kernel,
uložené soubory zůstanou.

## Ovládání

| Kde | Klávesy |
|---|---|
| Terminál | F1 nápověda, F2 Kalash Commander, F3 poslední příkaz, F4 editor, F5 monitor systému, Tab doplnění, ↑↓ historie, PgUp předchozí výpis |
| Terminály v záložkách | Ctrl+T nový, Ctrl+Mezera další, Ctrl+1 až 5 přímo, Ctrl+R přejmenovat, Ctrl+W zavřít |
| Editor | F2 uložit, F6 dokumentace, F7 terminál, F8 menu, F9 spustit nebo náhled webu, Alt+T další okno, F1 všechny klávesy |
| Commander | Tab panel, Enter otevřít nebo spustit skript, F3 číst, F4 upravit, F5 kopie, F6 přesun, F7 adresář, F8 smazat, F9 nový soubor, F11 jiný disk |
| Všude | F12 klávesnice CZ/US |

**Myš** funguje v editoru, Commanderu, nastavení a dialozích. Kliknutí vybere nebo přesune kurzor, dvojklik otevře soubor
nebo označí slovo, tažení označí text, kolečko posouvá (v terminálu ukáže předchozí výpis) a na klávesy v liště s nápovědou
jde klikat jako na tlačítka. Podporuje PS/2, USB pod UEFI (řadič xHCI) i virtuální počítače s QEMU nebo VMware, kde ukazatel
sleduje myš hostitele. USB myš na počítači s BIOSem jede, jen když ji BIOS vydává za PS/2.

Příkazy: `DISKS INSTALL DIR CD MD RD COPY XCOPY MOVE REN DEL DELTREE TYPE MORE EDIT TOUCH FIND
TREE ATTRIB ECHO CLS COLOR DATE TIME KEYB MEM VOL VER KC PAUSE CALL RUN SYSMON LOG
USER PASSWD PERM LOCK UPDATE DOMAIN SETTINGS DMESG ABOUT NET PING NSLOOKUP GET SERVE REBOOT EXIT`.
Podrobnosti vypíše `HELP příkaz`. Fungují masky (`*.TXT`), přesměrování (`>`, `>>`, `| MORE`)
a dávky `.BAT` s parametry `%1`–`%9`; po startu se spustí `AUTOEXEC.BAT`.

## Instalace na skutečný disk

`make usb` vyrobí `kalashos-usb.img`. Zapište ho na flashku (Rufus v režimu DD, balenaEtcher nebo `dd`)
a počítač z ní spusťte. Do virtuálního počítače nebo na CD je `kalashos.iso`, vyrobí ho `isogen.bat` (nebo `make iso`); jde zapsat i na flashku.
Obojí obsahuje čistý systém s ukázkami, ne soubory z `kalashos.img`. Z CD běží systém v paměti (aspoň 96 MB)
a bez instalace se změny ztratí.

Obojí startuje z UEFI i ze staršího BIOSu, pod UEFI je potřeba vypnout
Secure Boot. Systém nabídne instalaci; později ji spustí příkaz `INSTALL`, funguje i mezi
disky virtuálního počítače. **Instalace smaže celý vybraný disk**, i Windows. Nejdřív proto ukáže, co na něm je,
a chce napsat `SMAZAT`. Před tím si vytvoříte účet správce: jméno `admin` je dané, zadáte jen heslo, kterým se pak do
nainstalovaného systému přihlásíte. Když už na disku KalashOS je, umí vyměnit jen systém a soubory nechat.

Disk dostane MBR a jeden oddíl FAT16 (nejvýš 2 GB), zkopíruje se systém i všechny soubory z C:. Každý zápis
se hned přečte zpátky a porovná. `DISKS` vypíše disky a co na nich je. Vlastní ovladače jsou pro:

| Rozhraní | Řadiče |
|---|---|
| IDE | všechny kanály, i řadiče na nestandardních portech |
| SATA | AHCI |
| NVMe | SSD M.2 a PCIe |
| VirtIO | virtio-blk, virtio-scsi, staré i nové rozhraní |
| SCSI | LSI/Symbios 53C8xx, VMware PVSCSI |

Ostatní (flashky, karty RAID, SAS a starší SCSI) obslouží BIOS. Podržený Shift při startu
vypne vlastní ovladače a všechno půjde přes BIOS.

Pod UEFI služby BIOSu nejsou, takže:

- disky jedou jen s ovladači z tabulky; v nastavení počítače přepněte řadič z RAID, RST nebo VMD na AHCI,
- systém z flashky běží v paměti (potřebuje asi 256 MB) a změny souborů se po vypnutí ztratí,
- klávesnice funguje PS/2 (i v notebooku) a USB přes řadič xHCI, i za rozbočovačem. Počítač, který má jen
  starší USB 2, spusťte v režimu BIOS/CSM,
- na monitoru větším než 1920×1200 je obraz uprostřed.

Nainstalovaný disk startuje z obojího. Síťové karty jsou v části [Síť](#síť).

## Vypínání

`EXIT` nebo tlačítko na počítači; v Proxmoxu a jiných správcích virtuálních počítačů Shutdown.
Rozepsaná práce se uloží do relace a po startu ji vrátí F6.

## Další disky

Ostatní oddíly a flashky s FAT16 nebo FAT32 dostanou při startu písmena D:, E: a další. `D:` na disk
přepne, `VOL` je vypíše a v Commanderu je vybírá F11. Kopírovat a přesouvat jde i mezi disky.
Každý disk si pamatuje složku, ve které jste byli naposledy; `\DATA` bez písmene znamená aktuální disk.
NTFS, exFAT ani ext4 systém nečte. Flashku pod UEFI neuvidí, chybí ovladač USB disků; pod BIOSem ano,
když je zapojená už při startu.

## Aktualizace

`UPDATE` stáhne novou verzi z adresy v `SETTINGS`, `UPDATE soubor` ji vezme z disku nebo flashky
a `UPDATE http://…` odjinud. Vymění jen systém, soubory, účty a nastavení zůstanou. Každý zápis se
hned přečte zpátky; když disk selže, vrátí se původní verze. Vypnutí počítače během zápisu
(několik vteřin) ale systém poškodí, spraví ho instalační médium volbou Aktualizovat.

Balíček vyrobí `make update` nebo `updgen.bat` a podepíše ho klíčem `keys/update.pem`. Systém přijme jen balíček
s platným podpisem a vyšší verzí. Klíč do gitu nepatří: zálohujte si ho, bez něj další aktualizaci
nevydáte, a kdo ho získá, může vašim počítačům podstrčit cokoliv. Kdo si KalashOS sestavuje sám,
smaže `kernel/updkey.inc` a spustí `sh tools/mkupd.sh klic`.
Výchozí adresa vede na `update/kalashos.upd` v tomto repozitáři a funguje, jen když je repozitář veřejný.

## Nastavení a start

`SETTINGS` otevře okno s nastavením: rozlišení (i vlastní, 640×400 až 1920×1200), barvy, pevná
IP adresa, HTTP server, uživatelé, zabezpečení a start. F2 uloží `\SYSTEM\SETTINGS.CFG`
a změny platí po restartu; účty se ukládají hned.

Při startu ukáže Esc podrobný výpis (později `DMESG`), F8 spustí systém s výchozím
nastavením, třeba když se nepovede rozlišení. Ochrana hesel platí i tehdy.

Adresu a port zná i QEMU, proto je `tools/run.sh` čte z disku. Po jejich změně se při
restartu okno QEMU zavře a otevře znovu.

## Obnovení relace

Po startu a přihlášení nabídne systém předchozí relaci, **F6** ji obnoví: otevře editor se všemi
záložkami, neuloženým textem a kurzorem na svém místě, menu i dokumentaci, terminály s obsahem,
složkou, rozepsaným příkazem a historií, Commander, monitor i HTTP server. V červeném terminálu
zůstanou proměnné a funkce. Nevrátí se rozběhnutý skript, historie kroků zpět (Ctrl+Z) ani
neuložené změny v `SETTINGS`.

Stav se ukládá sám po vteřině bez psaní a při vypnutí, takže přežije i zavření okna QEMU. Každý
uživatel má svou relaci v `\SYSTEM\RELACE`; je to nešifrovaný soubor a jsou v něm i neuložené texty.
Dokud F6 nestisknete, prázdný terminál rozdělanou práci nepřepíše.

## Editor

Na obrazovce je najednou editor, vpravo menu (F8) a dole terminál (F7). Alt+T mezi nimi přepíná
(totéž dělá Ctrl+Tab), okraj aktivního okna bliká.
Nahoře je celá cesta k souboru a klávesy, dole řádek a sloupec.

**Záložky.** Editor jich má až 9, terminál 5. Ctrl+Mezera a Ctrl+číslo přepínají záložky aktivního
okna, Ctrl+N otevře nový editor, Ctrl+T nový terminál (černý, nebo červený KalashScript), Ctrl+W
záložku zavře. Jména nad 12 znaků rolují.

**Otevření souboru.** Do nové záložky napište jméno souboru z aktuální složky a stiskněte Ctrl+O.
V prázdné záložce otevře Ctrl+O Kalash Commander a vybraný soubor se otevře v editoru.

**Terminál u souboru.** Terminál se otevře ve složce souboru, který je v editoru, a při přepnutí na
soubor z jiné složky se přesune za ním. Kdo si v něm dá `CD` sám, zůstane tam, dokud terminál
nezavře a neotevře znovu (F7) u souboru z jiné složky; rozepsaný příkaz zůstane na místě.

**Autorun.** Přepínač v menu (F8) nebo v `SETTINGS`, volba se hned uloží. Každé uložení (F2, Ctrl+S,
F5) pak soubor spustí: `.KS` a `.BAT` v terminálu dole, kurzor zůstane v textu a chyba se ukáže
nahoře jako „CHYBA, ŘÁDEK 4“. Stránka `.HTM` poprvé spustí HTTP server a ukáže adresu, dál se
v prohlížeči obnovuje sama.

**Menu.** Slova (české a anglické slovníky, stačí psát začátek), dokumentace HTML, CSS, JavaScriptu
a KalashScriptu a šablony; Enter vloží slovo nebo příklad do textu. F6 otevře dokumentaci rovnou
u slova pod kurzorem, i uvnitř `<style>` a `<script>`.

**Inteligence.** Zapíná se v menu nebo v `SETTINGS` a volba se hned uloží na disk. Při psaní nabízí
značky, atributy, vlastnosti, hodnoty, metody a slova z otevřených souborů i ze slovníků; háčky psát
nemusíte a jazyk se pozná podle předchozích slov. Tab doplní, Ctrl+↑↓ vybere, Esc skryje. Zároveň
odsazuje a uzavírá závorky, uvozovky a značky. Slovníky jsou v `\SYSTEM\SLOVA`, slovo na řádek;
další jazyk přidá soubor `DE_WORDS.TXT` a podobně.

| Klávesa | Pomůcka |
|---|---|
| F9 | HTML, CSS a JS zveřejní složku přes HTTP server a ukáže adresu, skript `.KS` a `.BAT` spustí |
| Ctrl+E, Tab | rozbalí zkratku: `!`, `ul>li.bod*3>a`, v CSS `m10-20`, `df`, `jcc` |
| Ctrl+B | zkontroluje značky, závorky, uvozovky a středníky a skočí na chybu |
| Ctrl+P | zformátuje odsazení |
| Ctrl+K, Ctrl+D, Alt+↑↓ | zakomentuje, zdvojí, posune řádky |
| Ctrl+L, Ctrl+G | najít a nahradit, přejít na řádek |
| Ctrl+Z, Ctrl+R | vrátí změnu, zopakuje ji |

Kontrola hledá jen chyby zápisu, neověřuje názvy vlastností ani to, co kód dělá.

## Skripty KalashScript (.KS)

Spuštění: `RUN skript`, jen jméno skriptu, Enter v Commanderu nebo F9 v editoru
(při chybě skočí na její řádek). Přehled jazyka vypíše `RUN` bez parametrů,
ukázky jsou v `\SKRIPTY` (`AHOJ`, `HADEJ`, `HAD`, `PISKVOR`, `UKOLY`, `HODINY`, `SIT`, `ZALOHA`).
`BLUDISTE` je 3D hra s raycastingem: šipky, mezera střílí, M mapa, Esc konec.
Pro vlastní hry bez blikání slouží `frame(1)` (kreslit potají) a `frame(0)` (ukázat snímek),
pro plynulý pohyb `keydown("UP")`, které platí, dokud se klávesa drží, pro myš `mouse()` a pro zvuk
`sound(440, 200)`. Tóny hraje reproduktor počítače (PC speaker) na pozadí; bez něj je ticho, zvukové karty systém neumí.

F9 v editoru otevře dole terminál a skript v něm běží, text zůstává nahoře. Když skript
čeká na `input()` nebo `key()`, klávesnice patří terminálu a v jeho okraji bliká „čeká na vstup“.

Skripty jde psát i po řádcích v červeném terminálu KalashScript (Ctrl+T): výsledek výrazu se hned
vypíše, proměnné a funkce zůstávají do zavření záložky a fungují v něm i běžné příkazy (`DIR /W`).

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

## Síť

Podporované karty: Intel e1000 a 82574L (e1000e), Realtek RTL8139 a RTL8168/8111/810xE a VirtIO.
Realtek RTL8168 je napsaný podle dokumentace a na skutečné kartě zatím nevyzkoušený, QEMU ho neumí.
Adresa se získá přes DHCP při prvním použití.

| Příkaz | Co dělá |
|---|---|
| `NET` | adresa, brána, DNS, přenesená data; `/R` vyžádá adresu znovu |
| `PING server [počet]` | odezva |
| `NSLOOKUP server` | dotaz na DNS |
| `GET url [soubor]` | stažení přes http nebo https; `/S` jen zobrazit, `/Y` přepsat bez ptaní |
| `SERVE složka\|soubor [port]` | HTTP server na pozadí; bez parametrů stav, `/STOP` konec, `/N` bez obnovování |

`SERVE \WEB` zveřejní složku na `http://localhost:8080/` v prohlížeči na PC (je-li port obsazený,
vezme se další volný; skutečnou adresu vypíše `SERVE`). Do stránek HTML se přidá krátký skript,
který je po uložení souboru HTML, CSS nebo JS sám načte znovu. Server umí jen http bez
šifrování, v QEMU je dostupný jen z tohoto PC a složku `\SYSTEM` neposílá. Jména delší než 8.3 si zkrátí
(`index.html` najde `INDEX.HTM`) a texty z CP852 převádí na UTF-8.

**Nahrávání souborů.** `SERVE \WEB /U` se zeptá na heslo a pod výpis složky přidá formulář; ve složce
s `INDEX.HTM` je na adrese `/__kalash/nahrat`. Natrvalo se heslo nastaví v `SETTINGS` (Nahrávání z prohlížeče).
Existující soubor se přepíše až po potvrzení, do `\SYSTEM`, `\EFI` a na `AUTOEXEC.BAT` se nahrávat nedá a po
pěti špatných heslech server půl minuty nahrávání odmítá. Heslo i soubory jdou sítí nešifrovaně, takže jen v síti,
které věříte. Z příkazové řádky:

    curl -T foto.jpg -H "X-Heslo: heslo" http://localhost:8080/FOTO.JPG

Https ověřuje certifikát proti 112 kořenům z balíku Mozilla, jméno serveru i platnost, takže
musí sedět datum v systému. `GET /K` ověření vypne, pak ale nic nezaručuje, s kým mluvíte.
Umí TLS 1.0 až 1.2, server vyžadující TLS 1.3 odmítne. Ve WSL potřebuje ping ven
z QEMU povolení `net.ipv4.ping_group_range`, `make run` ho pod rootem nastaví sám
(platí do restartu WSL).

## Účty a protokol

`USER ADD jméno` založí účet a od té chvíle se při startu vyžaduje přihlášení; `LOCK`
stanici zamkne. Po několika špatných heslech (výchozí 5) se přihlášení zablokuje na 30 s
a s každým dalším pokusem na dvojnásobek, nejvýš na hodinu; restart to nezruší. Hesla jsou uložená jako solený SHA-256 (4096 kol). Chrání to jen
konzoli: disk šifrovaný není a kdo má přístup k `kalashos.img`, soubory přečte.

**Správce a uživatel.** První účet je správce, u dalších se `USER ADD` zeptá. `USER ADMIN jméno` správce přidá,
`/N` odebere. Uživatel nesmí do `\SYSTEM`, nezmění `AUTOEXEC.BAT` ani `\EFI` a příkazy jako `SETTINGS`, `USER`,
`INSTALL`, `UPDATE`, `PERM` nebo `DATE` mu musí heslem povolit správce, vždy jen na ten jeden příkaz.

**Práva ke složkám.** Bez pravidla smí do složky každý. Jakmile ho dostane, smí do ní jen ten, kdo je na seznamu, a správce.
Platí to i pro podsložky, dokud nemají vlastní seznam, a stejně pro skripty, Commander i HTTP server.

| Příkaz | Co dělá |
|---|---|
| `PERM` | vypíše pravidla |
| `PERM UCTO PAVEL RW` | Pavel smí číst i zapisovat |
| `PERM UCTO * R` | ostatní jen číst (`NIC` = nesmí vůbec) |
| `PERM UCTO @UCETNI RW` | totéž pro skupinu |
| `PERM UCTO /D` | pravidla zruší |

**Active Directory.** Počítač jde připojit do domény Windows (nebo Samba) a přihlašovat se doménovým účtem.
V `SETTINGS` nastavte jako server DNS řadič domény (z DHCP to ve firmě bývá samo) a pak:

| Příkaz | Co dělá |
|---|---|
| `DOMAIN JOIN firma.local` | připojí počítač, zeptá se na jeho jméno a na účet správce domény |
| `DOMAIN` | doména, počítač a skupiny přihlášeného |
| `DOMAIN TEST novak` | ověří účet a ukáže jeho skupiny a práva |
| `DOMAIN ADMINS KalashOS-Admins` | členové skupiny jsou správci, vedle `Domain Admins` (`-` to zruší) |
| `DOMAIN LEAVE` | odpojí počítač; `DOMAIN LEAVE spravce` smaže i jeho účet v doméně |

Přihlásit se jde jako `novak`, `FIRMA\novak` i `jan.novak@firma.cz`. Skupiny z domény, i vnořené, platí v pravidlech:
`PERM UCTO "@Účetní" RW`, jednotlivec se píše `NOVAK@FIRMA`. Změna skupin se projeví dalším přihlášením.
Místní účet stejného jména má přednost a místní správce musí zůstat, je to záloha pro výpadek domény.

Heslo se po síti neposílá, ověřuje ho Kerberos (jen AES) a LDAP je podepsaný a šifrovaný. Řadič se musí prokázat
klíčem, který má jen doména, takže podvržený server nikoho nepustí. Když řadič není na síti, přihlásí se posledních
deset lidí, kteří tu už byli, se skupinami z posledního přihlášení. Zásady skupiny (GPO), změna hesla, síťové disky
a účty z jiných důvěryhodných domén podporované nejsou. Zkoušeno proti Samba AD 4.19.

Změny souborů, přihlášení a starty se zapisují do `\SYSTEM\EVENTS.LOG` (příkaz `LOG`).

## Soubory mezi Windows/Linuxem a KalashOS

Při vypnutém systému přes mtools (texty jsou v kódování CP852):

    mdir  -i kalashos.img ::
    mcopy -i kalashos.img ::/README.TXT .
    mcopy -i kalashos.img soubor.txt ::/

## Struktura

    boot/boot.asm      zavaděč pro BIOS (LBA -> protected mode), boot/mbr.asm před ním na disku s oddíly
    boot/efi.c         zavaděč pro UEFI (\EFI\BOOT\BOOTX64.EFI), hlavička efihead.asm, přechod do 32 bitů efienter.asm
    kernel/boot.c      start, úvodní obrazovka, záznam DMESG
    kernel/logo.inc    logo (vygenerováno: tools/logo.py)
    kernel/settings.c  nastavení a okno SETTINGS
    kernel/web.c       HTTP server
    kernel/cpu.c       přerušení, časovač, RTC, vypnutí
    kernel/video.c     obraz Bochs VBE / VGA text, blikání, česká písmena, terminál
    boot/cdboot.asm    zavaděč z CD pro BIOS, ISO skládá tools/mkiso.py
    kernel/kbd.c       klávesnice PS/2
    kernel/mouse.c     myš PS/2 a vmmouse
    kernel/efi.c       běh bez BIOSu: časovač v procesoru, stránkování pro zařízení nad 4 GB
    kernel/xhci.c      USB klávesnice a myš pod UEFI
    kernel/disk.c      seznam disků; ovladače pci, ata, ahci, nvme, virtio, scsi (LSI, PVSCSI), bios
    kernel/install.c   INSTALL a DISKS
    kernel/fat.c       FAT16 a FAT32, písmena disků
    kernel/perm.c      práva ke složkám (PERM)
    kernel/update.c    UPDATE, balíček skládá a podepisuje tools/mkupd.sh
    kernel/nic.c       síťové karty Intel a Realtek (VirtIO je ve virtio.c)
    kernel/net.c       ARP, IP, ICMP, UDP, DHCP, DNS, TCP
    kernel/http.c      HTTP/1.1, HTTPS, stahování
    kernel/cacerts.inc kořenové certifikáty (vygenerováno nástrojem brssl)
    third_party/       knihovna BearSSL (licence MIT)
    kernel/ui.c        hlavička, patička, dialogy, rolování dlouhých textů
    kernel/shell.c     příkazový řádek
    kernel/terms.c     terminály v záložkách
    kernel/edit.c      editor: okna, záložky, úpravy textu
    kernel/menu.c      panel Menu a slovníky
    kernel/intel.c     našeptávač
    kernel/lang.c      barvy, kontrola, formátování a zkratky pro HTML, CSS a JavaScript
    kernel/pack.c      čtení dat uložených za jádrem
    kernel/kc.c        Kalash Commander
    kernel/script.c    KalashScript
    kernel/ksdoc.c     dokumentace (příklady KalashScriptu spouští i test)
    kernel/sysmon.c    monitor systému
    kernel/auth.c      účty a přihlášení
    kernel/domain.c    Active Directory: připojení, přihlášení, skupiny (DOMAIN)
    kernel/krb.c       Kerberos 5 a LDAP se zabezpečením GSSAPI
    kernel/log.c       protokol událostí
    disk/              výchozí obsah disku C:
    data/              dokumentace, šablony a slovníky (na obrazu hned za jádrem)

## Omezení

IPv4, jedno odchozí a 12 příchozích TCP spojení najednou, jen celá čísla ve skriptech. Názvy souborů 8.3.
Programy `.COM` a `.EXE` pro MS-DOS spustit nejdou. Potřebuje 64 MB paměti, editor otevře soubor do 512 KB.

## Licence dat

`data/CS_WORDS.TXT` a `data/EN_WORDS.TXT` vycházejí z [FrequencyWords](https://github.com/hermitdave/FrequencyWords)
(Hermit Dave, zdroj OpenSubtitles), licence CC BY-SA 4.0. Seznamy jsou zkrácené, pročištěné a převedené na slovo na řádek;
platí pro ně stejná licence.
