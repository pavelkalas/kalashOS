KalashOS Enterprise Edition 2.2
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
  LOCK                 zamknout stanici
  DMESG | MORE         co systém zjistil při startu (při startu Esc)
  Klávesa F8 při startu spustí systém s výchozím nastavením.

Síť:

  NET                  adresa, brána a DNS (přidělí se samy)
  PING SEZNAM.CZ       odezva serveru
  GET HTTPS://EXAMPLE.COM/ STRANKA.HTM     stažení souboru (http i https)
  SERVE \WEB           HTTP server; stránku otevřete v prohlížeči na PC,
                       po uložení změny se sama načte znovu
  SERVE /STOP          zastaví server

Skripty KalashScript (.KS):

  RUN                  přehled jazyka
  RUN SKRIPTY\HAD      spustit ukázku (had, hra)
  RUN SKRIPTY\SIT      síťové nástroje; další: PISKVOR, UKOLY, HODINY
  EDIT MUJ.KS          napsat vlastní, F9 ho spustí v terminálu dole,
                       F7 terminál otevře nebo zavře, F6 ukáže návod

Klávesnice se přepíná mezi CZ a US klávesou F12.
Na CZ klávesnici: \ je AltGr+Q, * je AltGr+- , > je AltGr+. , | je AltGr+W

Názvy souborů mají nejvýš 8 znaků a příponu do 3 znaků, bez mezer.
