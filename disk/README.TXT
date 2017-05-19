KalashOS 4.5
===============================

Rychlý start:

  DIR                  výpis adresáře
  MD DOPISY            nový adresář
  CD DOPISY            přechod do adresáře
  EDIT AHOJ.TXT        napsat nebo upravit soubor (F2 uloží, F10 konec)
  TYPE AHOJ.TXT        zobrazit soubor
  DEL AHOJ.TXT         smazat soubor
  CD ..                o úroveň výš
  RD DOPISY            smazat prázdný adresář
  KC                   Kalash Commander, správce souborů se dvěma panely

Správa:

  SETTINGS             nastavení: rozlišení, síť, server, uživatelé, hesla, start
  SYSMON               monitor systému (F5)
  LOG                  protokol událostí
  USER ADD JMENO       účet s heslem, pak se přihlašuje při startu
  USER ADMIN JMENO     udělat z uživatele správce (/N zase odebrat)
  PERM UCTO PAVEL RW   do složky UCTO smí jen Pavel (a správce)
  DOMAIN JOIN FIRMA.LOCAL   přihlašování účty z Active Directory (Windows, Samba)
  LOCK                 zamknout stanici
  UPDATE               nová verze systému, soubory zůstanou
  VOL                  disky a flashky; přepíná se napsáním D: nebo C:
  DMESG | MORE         co systém zjistil při startu (při startu Esc)
  Klávesa F8 při startu spustí systém s výchozím nastavením.

Síť:

  NET                  adresa, brána a DNS (přidělí se samy)
  PING SEZNAM.CZ       odezva serveru
  GET HTTPS://EXAMPLE.COM/ STRANKA.HTM     stažení souboru (http i https)
  SERVE \WEB           HTTP server; stránku otevřete v prohlížeči na PC,
                       po uložení změny se sama načte znovu
  SERVE \WEB /U        navíc jde soubory z prohlížeče i nahrát, s heslem
  SERVE /STOP          zastaví server

Obnovení relace:

  F6                   po startu vrátí otevřené soubory, terminály, menu
                       a další okna z minula, i neuložený text

Skripty KalashScript (.KS):

  RUN                  přehled jazyka
  RUN SKRIPTY\HAD      spustit ukázku (had, hra)
  RUN SKRIPTY\BLUDISTE 3D hra: šipky, mezera střílí, Esc konec
  RUN SKRIPTY\SIT      síťové nástroje; další: PISKVOR, UKOLY, HODINY
  EDIT MUJ.KS          napsat vlastní, F9 ho spustí v terminálu dole
  Ctrl+T               nový terminál, i červený KalashScript po řádcích

Editor a weby:

  EDIT WEB\INDEX.HTM   F9 ukáže adresu náhledu pro prohlížeč na PC
  F8                   Menu: slova, dokumentace HTML, CSS a JS, šablony,
                       Inteligence (napovídá při psaní, Tab doplní),
                       Autorun (každé uložení soubor hned spustí)
  F6                   dokumentace slova pod kurzorem
  F7                   terminál pod textem, ve složce souboru
  Alt+T, Ctrl+Tab      další okno: editor, terminál, menu
  Ctrl+N, Ctrl+T       nová záložka editoru, nový terminál
  Ctrl+Mezera, Ctrl+1  přepnutí záložky
  Ctrl+O               otevře soubor napsaný v nové záložce, jinak výběr
  F1                   všechny klávesy

Myš funguje v editoru, Commanderu, nastavení i dialozích: kliknutí vybere,
dvojklik otevře, tažení označí text a na klávesy v dolní liště jde klikat.

Klávesnice se přepíná mezi CZ a US klávesou F12.
Na CZ klávesnici: \ je AltGr+Q, * je AltGr+- , > je AltGr+. , | je AltGr+W

Názvy souborů mají nejvýš 8 znaků a příponu do 3 znaků, bez mezer.
