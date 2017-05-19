/* Dokumentace v panelu editoru: KalashScript je tady, HTML, CSS, JavaScript a sablony
 * v balicku dat (data/ *.DOC, format popisuje load()).
 * Tabulku cte i tools/test.py: overi, ze jsou popsane vsechny funkce,
 * a kazdy priklad spusti. Priklady proto musi fungovat samy o sobe. */
#include "edit.h"

typedef struct { const char *group, *name, *syntax, *params, *desc, *example; } Entry;

static const Entry docs[] = {
/* DOCS */
{ "Základy jazyka", "promenne", "jmeno = hodnota", "",
  "Proměnná vznikne prvním přiřazením. Hodnota je celé číslo, text, pole, mapa nebo null. Zkrácené zápisy: += -= *= /= %=. Pomocí let vznikne ve funkci vždy místní proměnná.",
  "x = 5\njmeno = \"Pavel\"\nx += 2\nprint(jmeno, x)\n" },
{ "Základy jazyka", "komentar", "# text   nebo   // text", "",
  "Zbytek řádku se při spuštění přeskočí.",
  "# tohle se neprovede\nprint(\"ahoj\")   // ani tohle\n" },
{ "Základy jazyka", "operatory", "+ - * / %   == != < <= > >=   and or not", "",
  "Plus spojuje i texty a pole. Dělení je celočíselné, % je zbytek po dělení. Porovnání vrací 1 nebo 0.",
  "a = 17\nprint(a / 5, a % 5)\nprint(\"cena \" + a + \" Kč\")\nif a > 10 and not (a == 20) { print(\"ano\") }\n" },
{ "Základy jazyka", "if", "if podmínka { ... } else if podmínka { ... } else { ... }",
  "podmínka   neplatí pro 0, \"\", [] a null",
  "Provede první blok, jehož podmínka platí. Složené závorky jsou povinné.",
  "vek = 18\nif vek < 15 {\n    print(\"dítě\")\n} else if vek < 18 {\n    print(\"mladistvý\")\n} else {\n    print(\"dospělý\")\n}\n" },
{ "Základy jazyka", "while", "while podmínka { ... }",
  "podmínka   testuje se před každým kolem",
  "Opakuje blok, dokud podmínka platí. Příkaz break cyklus ukončí, continue přejde na další kolo.",
  "n = 1\nwhile true {\n    n *= 2\n    if n > 100 { break }\n}\nprint(n)\n" },
{ "Základy jazyka", "for", "for i = od to do step krok { ... }",
  "od, do   první a poslední hodnota (včetně)\nkrok     nepovinný, výchozí 1, může být záporný",
  "Cyklus s počítadlem.",
  "for i = 1 to 3 { print(i) }\nfor i = 10 to 0 step -5 { print(i) }\n" },
{ "Základy jazyka", "in", "for prvek in pole { ... }",
  "pole   pole nebo text (pak po znacích)",
  "Projde postupně všechny prvky.",
  "for z in [\"pes\", \"kočka\"] {\n    print(z, len(z))\n}\n" },
{ "Základy jazyka", "func", "func jmeno(a, b) { ... return hodnota }",
  "a, b   parametry, nejvýš 16",
  "Vlastní funkce. Bez return vrátí null. Definuje se mimo ostatní bloky, klidně až pod místem použití.",
  "func obsah(a, b) {\n    let s = a * b\n    return s\n}\nprint(obsah(3, 4))\n" },
{ "Základy jazyka", "pole", "p = [1, 2, 3]   p[0]   p[-1]", "index   od 0; záporný počítá od konce",
  "Seznam libovolných hodnot, i dalších polí. Funkcím se předává odkazem, takže změna uvnitř je vidět i venku.",
  "p = [10, 20, 30]\np[0] = 99\nprint(p[0], p[-1], len(p))\ntabulka = [[1, 2], [3, 4]]\nprint(tabulka[1][0])\n" },
{ "Základy jazyka", "uvozovky", "\"text\"   nebo   'text'", "\\n nový řádek   \\t tabulátor   \\\" uvozovka\n\\\\ zpětné lomítko   \\x41 znak podle kódu",
  "V dvojitých uvozovkách platí sekvence se zpětným lomítkem, v jednoduchých se text bere doslova. Hodí se pro cesty.",
  "print(\"první\\ndruhý\")\nprint('C:\\SKRIPTY')\n" },
{ "Základy jazyka", "mapa", "m = {klic: hodnota, ...}   m.klic   m[\"klic\"]", "klic   jméno, číslo, nebo text v uvozovkách",
  "Hodnoty uložené pod jmény. Chybějící klíč vrátí null a u += začíná jako prázdný. Cyklus for k in m projde klíče. Předává se odkazem jako pole.",
  "clovek = {jmeno: \"Eva\", vek: 30}\nclovek.vek += 1\nclovek[\"mesto\"] = \"Brno\"\nfor k in clovek { print(k, \"=\", clovek[k]) }\npocty = {}\nfor z in \"abraka\" { pocty[z] += 1 }\nprint(pocty)\n" },
{ "Základy jazyka", "podmineny", "podmínka ? hodnota1 : hodnota2", "",
  "Zkrácené if, které vrací hodnotu.",
  "n = 7\nprint(n, n % 2 ? \"je liché\" : \"je sudé\")\n" },
{ "Základy jazyka", "try", "try { ... } catch chyba { ... }", "chyba   nepovinná proměnná s textem chyby",
  "Když v prvním bloku nastane chyba, skript neskončí, ale pokračuje druhým blokem. Hodí se pro soubory a síť. Ctrl+C zachytit nejde.",
  "try {\n    print(read(\"NENI.TXT\"))\n} catch chyba {\n    print(\"nešlo to:\", chyba)\n}\nprint(\"jedeme dál\")\n" },
{ "Základy jazyka", "error", "error(text)", "text   popis chyby",
  "Vyvolá vlastní chybu. Bez try ukončí skript a vypíše řádek.",
  "func podil(a, b) {\n    if b == 0 { error(\"nulou dělit nejde\") }\n    return a / b\n}\ntry { print(podil(6, 0)) } catch e { print(e) }\n" },
{ "Základy jazyka", "call", "call(jmeno, a, b, ...)", "jmeno   název funkce jako text\na, b    její parametry",
  "Zavolá funkci, jejíž jméno je v proměnné.",
  "func plus(a, b) { return a + b }\nfunc krat(a, b) { return a * b }\nfor f in [\"plus\", \"krat\"] { print(f, call(f, 3, 4)) }\n" },

{ "Obrazovka", "print", "print(a, b, ...)", "a, b   cokoli; oddělí se mezerou",
  "Vypíše hodnoty a přejde na nový řádek.", "print(\"Součet:\", 2 + 3)\nprint()\n" },
{ "Obrazovka", "out", "out(a, b, ...)", "a, b   cokoli; oddělí se mezerou",
  "Jako print, ale zůstane na řádku.", "for i = 1 to 5 { out(i + \" \") }\nprint()\n" },
{ "Obrazovka", "cls", "cls()", "", "Smaže obrazovku.", "cls()\nprint(\"čisto\")\n" },
{ "Obrazovka", "at", "at(x, y)", "x   sloupec od 0\ny   řádek od 0",
  "Přesune místo, kam bude psát další print nebo out.", "cls()\nat(10, 5)\nprint(\"tady\")\n" },
{ "Obrazovka", "put", "put(x, y, text)", "x, y   sloupec a řádek od 0\ntext   co se nakreslí",
  "Nakreslí text na dané místo. Neposouvá obrazovku a co se nevejde, ořízne. Vhodné pro hry.",
  "cls()\ncolor(0x0C)\nput(width() / 2, height() / 2, \"střed\")\ncolor()\n" },
{ "Obrazovka", "color", "color(barva)", "barva   0xPT: P = pozadí, T = text (0 až F);\n        bez parametru výchozí barva",
  "Barva dalšího textu. Základ: 1 modrá, 2 zelená, 4 červená, 7 šedá, E žlutá, F bílá.",
  "for b = 1 to 15 {\n    color(b)\n    out(b + \" \")\n}\ncolor(0x1E)\nprint(\"žlutá na modré\")\ncolor()\n" },
{ "Obrazovka", "box", "box(x, y, sirka, vyska, titulek)", "x, y     levý horní roh\ntitulek  nepovinný",
  "Nakreslí dvojitý rámeček aktuální barvou.", "cls()\nbox(5, 2, 30, 6, \"MENU\")\nput(8, 4, \"1 - Start\")\n" },
{ "Obrazovka", "width", "width()", "", "Počet sloupců obrazovky (128, v textovém režimu 80).", "print(repeat(\"-\", width() - 1))\n" },
{ "Obrazovka", "height", "height()", "", "Počet použitelných řádků. V terminálu pod editorem jich je méně, proto se jím vyplatí řídit.", "print(\"řádků:\", height())\n" },
{ "Obrazovka", "cursor", "cursor(zapnout)", "zapnout   1 nebo 0", "Ukáže nebo skryje blikající kurzor.", "cursor(1)\nsleep(300)\ncursor(0)\n" },
{ "Obrazovka", "msg", "msg(titulek, text)", "titulek, text   \\n v textu zalomí řádek",
  "Okno se zprávou, čeká na potvrzení.", "msg(\"Hotovo\", \"Vše proběhlo\\nv pořádku.\")\n" },
{ "Obrazovka", "ask", "ask(titulek, otazka)", "titulek, otazka   texty",
  "Okno s volbou Ano/Ne. Vrátí 1 pro Ano, jinak 0.", "if ask(\"Dotaz\", \"Pokračovat?\") {\n    print(\"jedeme dál\")\n}\n" },
{ "Obrazovka", "menu", "menu(titulek, polozky)", "polozky   pole textů",
  "Okno s nabídkou. Vrátí pořadí vybrané položky od 0, nebo -1 po Esc.",
  "v = menu(\"Co dál?\", [\"Nová hra\", \"Nastavení\", \"Konec\"])\nprint(v < 0 ? \"nic\" : \"vybráno \" + v)\n" },
{ "Obrazovka", "fill", "fill(x, y, sirka, vyska, znak)", "x, y   levý horní roh od 0\nznak   jeden znak",
  "Vyplní obdélník znakem v aktuální barvě.",
  "cls()\ncolor(0x1F)\nfill(5, 2, 30, 5, \" \")\nput(8, 4, \"modrá plocha\")\ncolor()\n" },
{ "Obrazovka", "frame", "frame(zapnout)", "zapnout   1 = kreslit potají, 0 = ukázat",
  "Pro hry bez blikání: po frame(1) není kreslení vidět, frame(0) ukáže celý snímek najednou.",
  "cls()\nfor i = 0 to 40 {\n    frame(1)\n    fill(0, 2, 60, 3, \" \")\n    put(i, 3, \"<o)))><\")\n    frame(0)\n    sleep(30)\n}\n" },

{ "Obrazovka", "progress", "progress(x, y, sirka, procenta)", "x, y       začátek pruhu\nprocenta   0 až 100",
  "Nakreslí ukazatel průběhu.",
  "cls()\nfor p = 0 to 100 step 5 {\n    progress(2, 3, 40, p)\n    sleep(20)\n}\n" },

{ "Vstup a čas", "input", "input(vyzva)", "vyzva   nepovinný text před zadáním",
  "Načte řádek z klávesnice jako text. Číslo z něj udělá int.", "jmeno = input(\"Jméno: \")\nprint(\"Ahoj \" + jmeno)\n" },
{ "Vstup a čas", "key", "key()", "", "Počká na klávesu a vrátí ji jako text: \"a\", \"ENTER\", \"ESC\", \"UP\", \"DOWN\", \"LEFT\", \"RIGHT\", \"F1\" a podobně.",
  "print(\"Stiskni klávesu\")\nk = key()\nprint(\"byla to\", k)\n" },
{ "Vstup a čas", "keyhit", "keyhit()", "", "Jako key, ale nečeká. Když nic není stisknuté, vrátí \"\".",
  "n = 0\nwhile n < 20 and keyhit() == \"\" {\n    n += 1\n    sleep(50)\n}\nprint(\"konec\", n)\n" },
{ "Vstup a čas", "keydown", "keydown(klavesa)", "klavesa   jméno jako u key, navíc\n          \"SHIFT\", \"CTRL\", \"ALT\"",
  "Vrátí 1, dokud se klávesa drží. Pro plynulý pohyb ve hrách, zvládne i víc kláves najednou.",
  "cls()\nx = 0\nfor i = 1 to 60 {\n    if keydown(\"RIGHT\") { x += 1 }\n    if keydown(\"LEFT\") { x = max(0, x - 1) }\n    put(x, 3, \" O \")\n    sleep(30)\n}\n" },
{ "Vstup a čas", "mouse", "mouse()", "", "Kde je myš: mapa se znakem x, y od levého horního rohu a b = 1, když se drží levé tlačítko.",
  "cls()\nfor i = 1 to 60 {\n    m = mouse()\n    put(0, 0, m.x + \", \" + m.y + \"   \")\n    if m.b { put(m.x, m.y, \"*\") }\n    sleep(20)\n}\n" },
{ "Vstup a čas", "sound", "sound(hz, ms)", "hz   výška tónu, 0 = pauza\nms   délka, nepovinná (100)",
  "Zahraje tón reproduktorem počítače a nečeká na konec, další tóny se řadí za sebe. Samotné sound(0) vše utiší. Vrátí, kolik tónů zbývá.",
  "for t in [262, 294, 330, 349, 392] {\n    sound(t, 120)\n}\nwhile sound(0, 10) > 1 { sleep(50) }\n" },
{ "Vstup a čas", "sleep", "sleep(ms)", "ms   milisekundy, přesnost 10 ms", "Počká zadanou dobu.", "for i = 3 to 1 step -1 {\n    print(i)\n    sleep(200)\n}\n" },
{ "Vstup a čas", "date", "date()", "", "Dnešní datum jako text DD.MM.RRRR.", "print(\"Dnes je\", date())\n" },
{ "Vstup a čas", "time", "time()", "", "Čas jako text HH:MM:SS.", "print(sub(time(), 0, 5))\n" },
{ "Vstup a čas", "ticks", "ticks()", "", "Milisekundy od startu systému. Rozdíl dvou hodnot změří, jak dlouho něco trvalo.",
  "t = ticks()\nfor i = 1 to 5000 { }\nprint(\"trvalo\", ticks() - t, \"ms\")\n" },
{ "Vstup a čas", "now", "now()", "",
  "Aktuální datum a čas jako mapa s klíči rok, mesic, den, hodina, minuta, sekunda a tyden (1 = pondělí).",
  "dny = [\"po\", \"út\", \"st\", \"čt\", \"pá\", \"so\", \"ne\"]\nt = now()\nprint(dny[t.tyden - 1], t.den, t.mesic, t.rok)\n" },

{ "Texty", "len", "len(x)", "x   text, pole nebo mapa", "Počet znaků textu, prvků pole nebo klíčů mapy.", "print(len(\"ahoj\"), len([1, 2]))\n" },
{ "Texty", "str", "str(x)", "x   cokoli", "Převede hodnotu na text.", "s = str(42)\nprint(s + s)\n" },
{ "Texty", "int", "int(text)", "text   číslo zapsané jako text, i \"0xFF\"", "Převede text na číslo. Když to číslo není, vrátí null.",
  "n = int(\"42\")\nprint(n + 1)\nif int(\"abc\") == null { print(\"to není číslo\") }\n" },
{ "Texty", "type", "type(x)", "x   cokoli", "Druh hodnoty: \"číslo\", \"text\", \"pole\", \"mapa\" nebo \"null\".", "print(type(5), type(\"a\"), type([]))\n" },
{ "Texty", "upper", "upper(text)", "text   text", "Převede na velká písmena, i česká.", "print(upper(\"příliš\"))\n" },
{ "Texty", "lower", "lower(text)", "text   text", "Převede na malá písmena, i česká.", "print(lower(\"KŮŇ\"))\n" },
{ "Texty", "sub", "sub(text, od, delka)", "od      první znak od 0; záporné od konce\ndelka   nepovinná, jinak do konce",
  "Vrátí část textu.", "s = \"KalashOS\"\nprint(sub(s, 0, 6), sub(s, -2))\n" },
{ "Texty", "find", "find(kde, co, od)", "kde   text nebo pole\nco    hledaný text nebo prvek\nod    nepovinný začátek (jen u textu)",
  "Vrátí pozici od 0, nebo -1, když nic nenajde.", "print(find(\"ahoj svete\", \"svet\"))\nif find([1, 2, 3], 5) < 0 { print(\"není tam\") }\n" },
{ "Texty", "replace", "replace(text, co, cim)", "co    nahrazovaný text\ncim   nový text",
  "Nahradí všechny výskyty.", "print(replace(\"a-b-c\", \"-\", \" \"))\n" },
{ "Texty", "split", "split(text, oddelovac)", "oddelovac   neprázdný text", "Rozdělí text na pole.",
  "for s in split(\"jan;eva;petr\", \";\") { print(s) }\n" },
{ "Texty", "join", "join(pole, oddelovac)", "oddelovac   text mezi prvky", "Spojí pole do textu.", "print(join([1, 2, 3], \" + \"))\n" },
{ "Texty", "trim", "trim(text)", "text   text", "Odstraní mezery a konce řádků z obou stran.", "print(\"[\" + trim(\"  ahoj  \") + \"]\")\n" },
{ "Texty", "pad", "pad(x, sirka)", "sirka   kladná: zarovná vlevo\n        záporná: zarovná vpravo",
  "Doplní mezerami na danou šířku. Hodí se pro tabulky.", "for r in [[\"rohlík\", 3], [\"chléb\", 42]] {\n    print(pad(r[0], 10) + pad(r[1], -5))\n}\n" },
{ "Texty", "repeat", "repeat(text, kolikrat)", "kolikrat   číslo", "Zopakuje text.", "print(repeat(\"=\", 20))\n" },
{ "Texty", "chr", "chr(kod)", "kod   0 až 255 (kódování CP852)", "Znak podle kódu.", "print(chr(65), chr(3), chr(219))\n" },
{ "Texty", "asc", "asc(text)", "text   použije se první znak", "Kód znaku.", "print(asc(\"A\"))\n" },
{ "Texty", "format", "format(vzor, a, b, ...)", "vzor   {} vloží hodnotu, {8} ji zarovná vlevo\n       na 8 znaků, {-8} vpravo",
  "Sestaví text podle vzoru.",
  "print(format(\"{} má {} let\", \"Eva\", 30))\nfor r in [[\"rohlík\", 3], [\"chléb\", 42]] { print(format(\"{10}{-5} Kč\", r[0], r[1])) }\n" },
{ "Texty", "starts", "starts(text, zacatek)", "zacatek   text",
  "Vrátí 1, když text tímto začíná.",
  "print(starts(\"https://a.cz\", \"https\"))\n" },
{ "Texty", "ends", "ends(text, konec)", "konec   text",
  "Vrátí 1, když text tímto končí.",
  "for f in files() { if ends(f, \".KS\") { out(f + \" \") } }\nprint()\n" },
{ "Texty", "count", "count(kde, co)", "kde   text nebo pole\nco    hledaný text nebo prvek",
  "Spočítá výskyty.",
  "print(count(\"abraka\", \"a\"), count([1, 2, 1], 1))\n" },
{ "Texty", "center", "center(x, sirka)", "sirka   počet znaků",
  "Doplní mezerami tak, aby byl text uprostřed.",
  "print(\"[\" + center(\"střed\", 15) + \"]\")\n" },
{ "Texty", "json_parse", "json_parse(text)", "text   data ve formátu JSON",
  "Převede JSON na mapy a pole. true a false budou 1 a 0, necelé nebo příliš velké číslo zůstane textem.",
  "d = json_parse('{\"jmeno\": \"Eva\", \"znamky\": [1, 2], \"prumer\": 1.5}')\nprint(d.jmeno, d.znamky[0], d.prumer)\n" },
{ "Texty", "json_text", "json_text(x)", "x   mapa, pole, text, číslo",
  "Převede hodnotu na JSON. S json_parse tak jdou data uložit do souboru a zase načíst.",
  "ukoly = [{co: \"nakoupit\", hotovo: 0}]\nwrite(\"TMP.JSN\", json_text(ukoly))\nprint(json_parse(read(\"TMP.JSN\"))[0].co)\nremove(\"TMP.JSN\")\n" },

{ "Pole a čísla", "push", "push(pole, a, b, ...)", "a, b   přidávané hodnoty", "Přidá prvky na konec pole a vrátí novou délku.",
  "p = []\npush(p, \"a\", \"b\")\nprint(p)\n" },
{ "Pole a čísla", "pop", "pop(pole, index)", "index   nepovinný, jinak poslední prvek", "Odebere prvek a vrátí ho.",
  "p = [1, 2, 3]\nprint(pop(p), pop(p, 0), p)\n" },
{ "Pole a čísla", "array", "array(pocet, hodnota)", "pocet     počet prvků\nhodnota   nepovinná, jinak 0", "Vytvoří pole dané délky.",
  "p = array(5, 0)\np[2] = 7\nprint(p)\n" },
{ "Pole a čísla", "sort", "sort(pole, funkce)", "pole     samá čísla, nebo samé texty\nfunkce   nepovinné jméno funkce(a, b), která vrátí 1,\n         když má být a před b",
  "Vrátí nové seřazené pole, původní nezmění.",
  "func starsi(a, b) { return a.vek > b.vek }\nprint(sort([3, 1, 2]))\nlide = [{jmeno: \"Eva\", vek: 30}, {jmeno: \"Jan\", vek: 41}]\nfor c in sort(lide, \"starsi\") { print(c.jmeno, c.vek) }\n" },
{ "Pole a čísla", "abs", "abs(n)", "n   číslo", "Absolutní hodnota.", "print(abs(-5))\n" },
{ "Pole a čísla", "min", "min(a, b, ...)", "a, b   čísla", "Nejmenší z čísel.", "print(min(4, 2, 8))\n" },
{ "Pole a čísla", "max", "max(a, b, ...)", "a, b   čísla", "Největší z čísel.", "print(max(4, 2, 8))\n" },
{ "Pole a čísla", "rnd", "rnd(n)", "n   kladné číslo", "Náhodné číslo od 0 do n-1.", "print(\"Kostka:\", rnd(6) + 1)\n" },
{ "Pole a čísla", "range", "range(od, do, krok)", "krok   nepovinný, jinak 1",
  "Pole čísel, krajní hodnoty včetně.",
  "print(range(1, 5), range(10, 0, -5))\n" },
{ "Pole a čísla", "insert", "insert(pole, index, hodnota)", "index   kam vložit; délka pole = na konec",
  "Vloží prvek doprostřed a vrátí novou délku.",
  "p = [1, 3]\ninsert(p, 1, 2)\nprint(p)\n" },
{ "Pole a čísla", "slice", "slice(pole, od, pocet)", "od      první prvek od 0; záporné od konce\npocet   nepovinný, jinak do konce",
  "Vrátí část pole jako nové pole.",
  "p = range(1, 9)\nprint(slice(p, 2, 3), slice(p, -2))\n" },
{ "Pole a čísla", "reverse", "reverse(x)", "x   pole nebo text",
  "Vrátí obrácené pořadí.",
  "print(reverse([1, 2, 3]), reverse(\"kobyla\"))\n" },
{ "Pole a čísla", "shuffle", "shuffle(pole)", "pole   pole",
  "Vrátí pole v náhodném pořadí.",
  "print(shuffle(range(1, 6)))\n" },
{ "Pole a čísla", "sum", "sum(pole)", "pole   samá čísla",
  "Součet prvků.",
  "print(sum([1, 2, 3]))\n" },
{ "Pole a čísla", "map", "map(pole, funkce)", "funkce   jméno funkce s jedním parametrem",
  "Pošle každý prvek funkci a vrátí pole výsledků.",
  "func dvakrat(x) { return x * 2 }\nprint(map([1, 2, 3], \"dvakrat\"), map([\"a\", \"b\"], \"upper\"))\n" },
{ "Pole a čísla", "filter", "filter(pole, funkce)", "funkce   jméno funkce, která vrátí 1 nebo 0",
  "Vrátí jen prvky, pro které funkce platí.",
  "func sude(x) { return x % 2 == 0 }\nprint(filter(range(1, 10), \"sude\"))\n" },
{ "Pole a čísla", "reduce", "reduce(pole, funkce, zacatek)", "funkce    jméno funkce(mezivýsledek, prvek)\nzacatek   první mezivýsledek",
  "Spojí všechny prvky do jedné hodnoty.",
  "func krat(a, b) { return a * b }\nprint(\"5! =\", reduce(range(1, 5), \"krat\", 1))\n" },
{ "Pole a čísla", "clone", "clone(x)", "x   pole nebo mapa",
  "Vytvoří samostatnou kopii i s vnořenými daty.",
  "a = [1, [2, 3]]\nb = clone(a)\nb[1][0] = 9\nprint(a, b)\n" },
{ "Pole a čísla", "keys", "keys(mapa)", "mapa   mapa",
  "Pole klíčů v pořadí, jak vznikly.",
  "print(sort(keys({b: 1, a: 2})))\n" },
{ "Pole a čísla", "values", "values(mapa)", "mapa   mapa",
  "Pole hodnot mapy.",
  "print(sum(values({a: 1, b: 2})))\n" },
{ "Pole a čísla", "has", "has(kde, co)", "kde   mapa, pole nebo text\nco    klíč, prvek nebo část textu",
  "Vrátí 1, když tam je, jinak 0.",
  "m = {a: 1}\nprint(has(m, \"a\"), has([1, 2], 3), has(\"ahoj\", \"ho\"))\n" },
{ "Pole a čísla", "del", "del(mapa, klic)", "klic   text",
  "Smaže klíč z mapy. Vrátí 1, když existoval.",
  "m = {a: 1, b: 2}\ndel(m, \"a\")\nprint(m)\n" },
{ "Pole a čísla", "pow", "pow(a, n)", "n   nezáporný mocnitel",
  "Mocnina.",
  "print(pow(2, 10))\n" },
{ "Pole a čísla", "sqrt", "sqrt(n)", "n   nezáporné číslo",
  "Odmocnina zaokrouhlená dolů.",
  "print(sqrt(144), sqrt(10))\n" },
{ "Pole a čísla", "hex", "hex(n)", "n   číslo",
  "Zápis v šestnáctkové soustavě. Zpátky převede int(\"0x\" + text).",
  "print(hex(255), int(\"0xFF\"))\n" },
{ "Pole a čísla", "bin", "bin(n)", "n   číslo",
  "Zápis ve dvojkové soustavě.",
  "print(bin(10))\n" },
{ "Pole a čísla", "band", "band(a, b)", "a, b   čísla",
  "Bitový součin (AND).",
  "print(band(12, 10))\n" },
{ "Pole a čísla", "bor", "bor(a, b)", "a, b   čísla",
  "Bitový součet (OR).",
  "print(bor(12, 10))\n" },
{ "Pole a čísla", "bxor", "bxor(a, b)", "a, b   čísla",
  "Bitový výlučný součet (XOR).",
  "print(bxor(12, 10))\n" },
{ "Pole a čísla", "shl", "shl(a, n)", "a, n   čísla",
  "Bitový posun doleva o n míst.",
  "print(shl(1, 8))\n" },
{ "Pole a čísla", "shr", "shr(a, n)", "a, n   čísla",
  "Bitový posun doprava o n míst.",
  "print(shr(256, 4))\n" },

{ "Soubory", "read", "read(soubor)", "soubor   cesta, nejvýš 1 MB", "Vrátí obsah souboru jako text s konci řádků \\n. Když soubor chybí, skript skončí chybou.",
  "write(\"TMP.TXT\", \"jedna\\ndva\")\nfor radek in split(read(\"TMP.TXT\"), \"\\n\") {\n    print(radek)\n}\nremove(\"TMP.TXT\")\n" },
{ "Soubory", "write", "write(soubor, text)", "soubor   cesta\ntext     obsah", "Zapíše soubor. Existující přepíše bez ptaní!",
  "write(\"TMP.TXT\", \"ahoj\\n\")\nprint(size(\"TMP.TXT\"))\nremove(\"TMP.TXT\")\n" },
{ "Soubory", "append", "append(soubor, text)", "soubor   cesta\ntext     co se připíše", "Připíše na konec. Když soubor neexistuje, vytvoří ho.",
  "append(\"DENIK.TXT\", date() + \" zápis\\n\")\nprint(read(\"DENIK.TXT\"))\n" },
{ "Soubory", "exists", "exists(cesta)", "cesta   soubor nebo adresář", "Vrátí 1, když cesta existuje, jinak 0.", "if not exists(\"NENI.TXT\") { print(\"nemám ho\") }\n" },
{ "Soubory", "isdir", "isdir(cesta)", "cesta   soubor nebo adresář", "Vrátí 1 pro adresář, jinak 0.", "print(isdir('\\'))\n" },
{ "Soubory", "size", "size(soubor)", "soubor   cesta", "Velikost v bajtech.", "write(\"TMP.TXT\", \"12345\")\nprint(size(\"TMP.TXT\"), \"bajtů\")\nremove(\"TMP.TXT\")\n" },
{ "Soubory", "remove", "remove(soubor)", "soubor   cesta", "Smaže soubor bez ptaní. Prázdný adresář smaže rmdir.",
  "write(\"TMP.TXT\", \"\")\nif ask(\"Smazat\", \"Opravdu?\") or true { remove(\"TMP.TXT\") }\n" },
{ "Soubory", "mkdir", "mkdir(adresar)", "adresar   cesta", "Vytvoří adresář.", "if not exists(\"DATA\") { mkdir(\"DATA\") }\n" },
{ "Soubory", "files", "files(maska)", "maska   nepovinný adresář nebo maska", "Pole názvů souborů a adresářů.",
  "for f in files('\\*.*') {\n    print(pad(f, 14), isdir('\\' + f))\n}\n" },
{ "Soubory", "cwd", "cwd()", "", "Aktuální adresář.", "print(cwd())\n" },
{ "Soubory", "lines", "lines(soubor)", "soubor   cesta",
  "Vrátí řádky souboru jako pole.",
  "write(\"TMP.TXT\", \"jedna\\ndva\\n\")\nfor r in lines(\"TMP.TXT\") { print(\"-\", r) }\nremove(\"TMP.TXT\")\n" },
{ "Soubory", "copy", "copy(odkud, kam)", "odkud, kam   cesty k souborům",
  "Zkopíruje soubor. Existující cíl přepíše.",
  "write(\"A.TMP\", \"x\")\ncopy(\"A.TMP\", \"B.TMP\")\nprint(files(\"*.TMP\"))\nremove(\"A.TMP\")\nremove(\"B.TMP\")\n" },
{ "Soubory", "rename", "rename(stary, novy)", "stary, novy   cesty",
  "Přejmenuje nebo přesune soubor či adresář.",
  "write(\"A.TMP\", \"x\")\nrename(\"A.TMP\", \"C.TMP\")\nprint(exists(\"A.TMP\"), exists(\"C.TMP\"))\nremove(\"C.TMP\")\n" },
{ "Soubory", "rmdir", "rmdir(adresar)", "adresar   prázdný adresář",
  "Smaže prázdný adresář.",
  "mkdir(\"TMPDIR\")\nrmdir(\"TMPDIR\")\nprint(exists(\"TMPDIR\"))\n" },

{ "Systém", "run", "run(prikaz)", "prikaz   text jako v terminálu", "Provede příkaz terminálu nebo jiný skript. Seznam příkazů je dole v této nabídce.",
  "run(\"VER\")\nrun('DIR \\ /W')\n" },
{ "Systém", "output", "output(prikaz)", "prikaz   text jako v terminálu", "Provede příkaz a jeho výpis vrátí jako text.",
  "s = output(\"MEM\")\nprint(\"řádků:\", len(split(s, \"\\n\")))\n" },
{ "Systém", "args", "args()", "", "Pole parametrů, se kterými byl skript spuštěn. Například RUN SKRIPT a b vrátí [a, b].",
  "a = args()\nif len(a) == 0 { print(\"bez parametrů\") }\nfor x in a { print(x) }\n" },
{ "Systém", "user", "user()", "", "Jméno přihlášeného uživatele.", "print(\"Ahoj\", user())\n" },
{ "Systém", "exit", "exit()", "", "Ihned ukončí skript.", "print(\"konec\")\nexit()\nprint(\"sem se nedojde\")\n" },

{ "Síť", "http_get", "http_get(url)", "url   http:// nebo https://",
  "Stáhne stránku a vrátí ji jako text (nejvýš 1 MB, čeština se převede z UTF-8). Když se to nepovede, nastane chyba, proto patří do try.",
  "try {\n    s = http_get(\"https://example.com/\")\n    print(\"délka\", len(s))\n    print(sub(s, find(s, \"<title>\") + 7, 14))\n} catch chyba {\n    print(\"nejde to:\", chyba)\n}\n" },
{ "Síť", "http_post", "http_post(url, data, typ)", "data   text; mapa nebo pole se pošle jako JSON\ntyp    nepovinný Content-Type",
  "Odešle data metodou POST a vrátí odpověď jako text.",
  "try {\n    s = http_post(\"https://httpbin.org/post\", {jmeno: \"Eva\"})\n    print(json_parse(s).json.jmeno)\n} catch chyba { print(chyba) }\n" },
{ "Síť", "download", "download(url, soubor)", "url      http:// nebo https://\nsoubor   kam uložit; existující přepíše",
  "Stáhne soubor libovolné velikosti na disk a vrátí počet bajtů.",
  "try {\n    print(download(\"https://example.com/\", \"TMP.HTM\"), \"bajtů\")\n    remove(\"TMP.HTM\")\n} catch chyba { print(chyba) }\n" },
{ "Síť", "ping", "ping(server)", "server   jméno nebo adresa",
  "Doba odezvy v ms, nebo -1, když server neodpověděl. Neexistující jméno je chyba.",
  "try {\n    ms = ping(\"example.com\")\n    print(ms < 0 ? \"neodpovídá\" : \"odezva \" + ms + \" ms\")\n} catch chyba { print(chyba) }\n" },
{ "Síť", "resolve", "resolve(server)", "server   jméno",
  "Zjistí v DNS adresu IP.",
  "try { print(resolve(\"example.com\")) } catch chyba { print(chyba) }\n" },
{ "Síť", "ip", "ip()", "",
  "Adresa IP tohoto počítače.",
  "try { print(\"moje adresa\", ip()) } catch chyba { print(chyba) }\n" },
{ "Síť", "urlenc", "urlenc(text)", "text   co má být v adrese",
  "Zakóduje mezery, diakritiku a další znaky pro použití v URL.",
  "print(\"https://cs.wikipedia.org/wiki/\" + urlenc(\"Žluťoučký kůň\"))\n" },

{ "Hotové příklady", "nabidka", "vlastní nabídka ovládaná šipkami", "", "Totéž co funkce menu, ale napsané ručně, takže si vzhled můžete upravit.",
  "volby = [\"Nová hra\", \"Nastavení\", \"Konec\"]\nv = 0\ncls()\nbox(2, 1, 24, len(volby) + 2, \"MENU\")\nwhile true {\n    for i = 0 to len(volby) - 1 {\n        if i == v { color(0x2F) } else { color() }\n        put(4, 2 + i, pad(volby[i], 20))\n    }\n    k = key()\n    if k == \"UP\" and v > 0 { v -= 1 }\n    if k == \"DOWN\" and v < len(volby) - 1 { v += 1 }\n    if k == \"ENTER\" { break }\n}\ncolor()\nat(0, 8)\nprint(\"Vybráno:\", volby[v])\n" },
{ "Hotové příklady", "prubeh", "ukazatel průběhu", "", "Pruh, který se postupně plní.",
  "for i = 0 to 20 {\n    at(0, 10)\n    out(\"[\" + repeat(\"#\", i) + repeat(\".\", 20 - i) + \"] \" + i * 5 + \" %\")\n    sleep(30)\n}\nprint()\n" },
{ "Hotové příklady", "statistika", "součet velikostí souborů", "", "Projde aktuální adresář a sečte velikosti souborů.",
  "celkem = 0\nn = 0\nfor f in files() {\n    if isdir(f) { continue }\n    print(pad(f, 14) + pad(size(f), -9))\n    celkem += size(f)\n    n += 1\n}\nprint(n, \"souborů,\", celkem, \"bajtů\")\n" },
{ "Hotové příklady", "animace", "rolující text", "", "Dlouhý text posouvá na jednom řádku, dokud nestisknete klávesu.",
  "t = \"Tohle je dlouhý text, který se posouvá zprava doleva.     \"\ncls()\nwhile keyhit() == \"\" {\n    put(5, 3, sub(t, 0, 30))\n    t = sub(t, 1) + t[0]\n    sleep(80)\n}\n" },
{ "Hotové příklady", "kalkulacka", "kalkulačka", "",
  "Čte dvě čísla a operaci, chybný vstup zkusí znovu.",
  "func cislo(vyzva) {\n    while true {\n        let n = int(input(vyzva))\n        if n != null { return n }\n        print(\"To není číslo.\")\n    }\n}\na = 6\nb = 7\nif len(args()) == 0 and ask(\"Kalkulačka\", \"Použít ukázková čísla 6 a 7?\") == 0 {\n    a = cislo(\"a = \")\n    b = cislo(\"b = \")\n}\nprint(a + b, a - b, a * b, b ? a / b : \"nelze\")\n" },
{ "Hotové příklady", "slova", "četnost slov v textu", "",
  "Ukazuje mapu jako počítadlo a řazení vlastní funkcí.",
  "func vic(a, b) { return pocty[a] > pocty[b] }\npocty = {}\nfor w in split(\"pes kočka pes kůň pes kůň\", \" \") { pocty[w] += 1 }\nfor w in sort(keys(pocty), \"vic\") { print(format(\"{10}{-3}\", w, pocty[w])) }\n" },
{ "Hotové příklady", "nastaveni", "nastavení uložené v souboru", "",
  "Načte mapu z JSON souboru, a když ještě není, použije výchozí hodnoty.",
  "try { n = json_parse(read(\"NASTAV.JSN\")) }\ncatch { n = {barva: 0x0A, spusteni: 0} }\nn.spusteni += 1\nwrite(\"NASTAV.JSN\", json_text(n))\ncolor(n.barva)\nprint(\"Spuštěno\", n.spusteni, \"krát\")\ncolor()\n" },
/* KONEC */
};
#define NDOC ((int)(sizeof docs / sizeof *docs))

static const struct { const char *title, *file; int lang; } books[NBOOK] = {
    { "KalashScript Docs", NULL, L_KS }, { "HTML Docs", "HTML.DOC", L_HTML }, { "CSS Docs", "CSS.DOC", L_CSS },
    { "JS Docs", "JS.DOC", L_JS }, { "Šablony", "SABLONY.DOC", L_HTML },
};
#define MAXENT 128
static Entry web[NBOOK][MAXENT];
static int  nweb[NBOOK];                            /* -1 = balicek dat chybi */
static struct { int sel, top, scroll; } at[NBOOK];  /* vybrane heslo, posun seznamu a popisu */
static int  book;
#define sel    at[book].sel
#define top    at[book].top
#define scroll at[book].scroll
static bool overflow;
static int  page_rows = 8;                          /* radku seznamu */

/* "= skupina", "@ nazev | syntaxe", ": parametr", "> radek prikladu", ostatni je popis.
 * Casti se skladaji primo v nactenem textu: vysledek je vzdy kratsi nez zdroj. */
static void load(int b)
{
    char *r = pack_get(books[b].file, NULL), *w = r;
    const char *group = "";
    Entry *e = NULL;
    char part = 0;
    nweb[b] = -1;
    if (!r) return;
    nweb[b] = 0;
    while (*r) {
        char c = *r;
        char kind = (c == '=' || c == '@' || c == ':' || c == '>') && (r[1] == ' ' || r[1] == '\n') ? c : '.';
        if (c == '\n') { r++; continue; }
        if (kind != part || kind == '=' || kind == '@') {       /* nova cast: ukoncit predchozi */
            if (part) *w++ = 0;
            if (kind == '=') group = w;
            else if (kind == '@') {
                if (nweb[b] == MAXENT) break;
                e = &web[b][nweb[b]++];
                *e = (Entry){ group, w, "", "", "", "" };
            } else if (e && kind == ':') e->params = w;
            else if (e && kind == '>') e->example = w;
            else if (e) e->desc = w;
        } else if (kind == '.') *w++ = ' ';
        else if (kind == ':') *w++ = '\n';
        part = kind;
        if (kind != '.') r += r[1] == ' ' ? 2 : 1;
        while (*r && *r != '\n') {
            if (kind == '@' && !e->syntax[0] && r[0] == ' ' && r[1] == '|') { *w++ = 0; r += 3; e->syntax = w; }
            else *w++ = *r++;
        }
        if (*r) r++;
        if (kind == '>') *w++ = '\n';
    }
    *w = 0;
}

static int count(void)
{
    static int n;
    const char *a, *b, *c;
    if (book != BOOK_KS) { if (!nweb[book]) load(book); return nweb[book] > 0 ? nweb[book] : 0; }
    if (!n) for (n = NDOC; shell_cmd_info(n - NDOC, &a, &b, &c); n++) { }
    return n;
}

/* za tabulkou KalashScriptu pokracuji prikazy terminalu primo ze shellu */
static Entry get(int i)
{
    static char ex[48];
    if (book != BOOK_KS) return web[book][i];
    if (i < NDOC) return docs[i];
    Entry d = { "Příkazy terminálu", "", "", "", "", ex };
    shell_cmd_info(i - NDOC, &d.name, &d.syntax, &d.desc);
    d.params = "[ ] = nepovinná část,  | = jedna z možností";
    snprintf(ex, sizeof ex, "run(\"%s\")\n", d.name);
    return d;
}

void doc_open(int b) { book = b; }
int  doc_book(void) { return book; }
const char *doc_title(void) { return books[book].title; }

const char *doc_name(int b, int i)
{
    int old = book;
    book = b;
    const char *r = i < count() ? get(i).name : NULL;
    book = old;
    return r;
}

int doc_lang(void)
{
    if (book != BOOK_SNIP) return books[book].lang;
    const char *g = count() ? get(sel).group : "";
    return !strcmp(g, "CSS") ? L_CSS : !strcmp(g, "JavaScript") ? L_JS : !strcmp(g, "KalashScript") ? L_KS : L_HTML;
}

void script_list(void)
{
    const char *g = "";
    for (int i = 0; i < NDOC; i++) {
        if (!strchr(docs[i].syntax, '(') || !strcmp(docs[i].group, "Základy jazyka") || !strcmp(docs[i].group, "Hotové příklady")) continue;
        if (strcmp(g, docs[i].group)) {
            if (*g) term_putc('\n');
            g = docs[i].group;
            term_color((term_base & 0xF0) | 0x0E);
            kprintf("%-14s", g);
            term_color(term_base);
        }
        if (term_x + (int)strlen(docs[i].name) + 1 >= term_cols) kprintf("\n%-14s", "");
        kprintf("%s ", docs[i].name);
    }
    term_putc('\n');
}

bool doc_find(const char *word, int len)
{
    for (int i = 0; len && i < count(); i++) {
        Entry d = get(i);
        if ((int)strlen(d.name) != len) continue;
        int k = 0;                                  /* prikazy terminalu a HTML bez ohledu na velikost */
        while (k < len && (book == BOOK_KS && i < NDOC ? d.name[k] == word[k] : tolow(word[k]) == tolow(d.name[k]))) k++;
        if (k == len) { sel = i; scroll = 0; return true; }
    }
    if (book == BOOK_KS) return false;
    for (int i = 0; len > 1 && i < count(); i++)    /* slovo uvnitr zapisu, napr. "gap" u mrizky */
        for (const char *p = get(i).syntax, *s = p; *p; p++) {
            int k = 0;
            while (k < len && tolow(p[k]) == tolow(word[k])) k++;
            if (k == len && !wordch(p[k]) && p[k] != '-' && (p == s || (!wordch(p[-1]) && p[-1] != '-'))) { sel = i; scroll = 0; return true; }
        }
    return false;
}

const char *doc_example(bool script)
{
    if (!count()) return "";
    return book != BOOK_KS || script || sel < NDOC ? get(sel).example : get(sel).name;
}

bool doc_key(int k)
{
    int n = count(), page = page_rows - 1, old = sel;
    if (!n) return false;
    switch (k) {
    case KEY_UP:   if (sel) sel--; break;
    case KEY_DOWN: if (sel + 1 < n) sel++; break;
    case KEY_PGUP: sel = sel > page ? sel - page : 0; break;
    case KEY_PGDN: sel = sel + page < n ? sel + page : n - 1; break;
    case KEY_HOME: sel = 0; break;
    case KEY_END:  sel = n - 1; break;
    case KEY_RIGHT: {                               /* dalsi skupina */
        const char *g = get(sel).group;
        int i = sel;
        while (i < n && !strcmp(get(i).group, g)) i++;
        if (i < n) sel = i;
        break;
    }
    case KEY_LEFT: {                                /* zacatek skupiny, pak predchozi */
        int i = sel;
        if (i && strcmp(get(i - 1).group, get(i).group)) i--;
        while (i && !strcmp(get(i - 1).group, get(i).group)) i--;
        sel = i;
        break;
    }
    case KEY_DOWN | K_CTRL: if (overflow) scroll++; return true;
    case KEY_UP | K_CTRL:   if (scroll) scroll--; return true;
    default:
        if (k <= 32 || k > 255 || !wordch(k)) return false;
        for (int i = 1; i <= n; i++)                /* pismeno = dalsi polozka od nej */
            if (toup(get((sel + i) % n).name[0]) == toup(k)) { sel = (sel + i) % n; break; }
    }
    if (sel != old) scroll = 0;
    return true;
}

void doc_click(int r)
{
    const char *g = "";
    int line = 0, n = count();
    if (r < 0 || r >= page_rows) return;
    for (int i = 0; i < n; i++, line++) {
        const char *gi = get(i).group;
        if (strcmp(g, gi)) { g = gi; line++; }
        if (line == top + r) { if (sel != i) scroll = 0; sel = i; return; }
    }
}

/* ---- popis: poskladat radky a zobrazit vyrez ---- */
#define MAXLN 80
static struct { char s[160]; u8 attr; bool code; } ln[MAXLN];
static int nln;

static void add(const char *s, int len, u8 attr, bool code)
{
    if (nln == MAXLN) return;
    if (len > 159) len = 159;
    memcpy(ln[nln].s, s, len);
    ln[nln].s[len] = 0;
    ln[nln].attr = attr;
    ln[nln++].code = code;
}

static void add_lines(const char *s, u8 attr, bool code)
{
    while (*s) {
        int n = 0;
        while (s[n] && s[n] != '\n') n++;
        add(s, n, attr, code);
        s += n + (s[n] != 0);
    }
}

static void add_wrapped(const char *s, int w, u8 attr)
{
    while (*s) {
        int n = strlen(s);
        if (n > w) for (n = w; n > 1 && s[n] != ' '; n--) { }
        add(s, n, attr, false);
        s += n;
        while (*s == ' ') s++;
    }
}

static void add_params(const char *s, int w)
{
    char b[160];
    while (*s) {
        int n = 0;
        while (s[n] && s[n] != '\n') n++;
        strlcpy(b, s, n < 159 ? n + 1 : 160);
        add_wrapped(b, w, 0x0B);
        s += n + (s[n] != 0);
    }
}

void doc_draw(int x, int y, int w, int rows, bool focus)        /* vnitrek panelu */
{
    int lh = rows / 3, n = count(), line = 0, sel_line = 0, total = 0, nw = book == BOOK_KS ? 12 : 16;
    const char *g = "";
    v_fill(x, y, w, rows, ' ', 0x07);
    if (!n) { v_text(x + 1, y + 1, "Data nejsou na disku. Spusťte znovu make.", 0x0C, BL_NONE); return; }
    if (SCR_W < 100) nw -= 2;
    for (int i = 0; i < n; i++) {                   /* seznam ma navic radky s nazvy skupin */
        const char *gi = get(i).group;
        if (strcmp(g, gi)) { g = gi; total++; }
        if (i == sel) sel_line = total;
        total++;
    }
    page_rows = lh;
    if (sel_line - 1 < top) top = sel_line - 1;     /* at je videt i nadpis skupiny */
    if (sel_line >= top + lh) top = sel_line - lh + 1;

    g = "";
    for (int i = 0; i < n; i++) {
        Entry d = get(i);
        if (strcmp(g, d.group)) {
            g = d.group;
            if (line >= top && line < top + lh) v_text(x + 1, y + line - top, g, 0x0E, BL_NONE);
            line++;
        }
        if (line >= top && line < top + lh) {
            int r = y + line - top;
            u8 a = i != sel ? 0x07 : focus ? 0x30 : 0x70;
            v_fill(x, r, w, 1, ' ', a);
            for (int k = 0; d.name[k] && k < nw - 1; k++) v_put(x + 3 + k, r, d.name[k], i == sel ? a : 0x0B, BL_NONE);
            for (int k = 0; d.syntax[k] && x + 3 + nw + k < x + w - 1; k++) v_put(x + 3 + nw + k, r, d.syntax[k], i == sel ? a : 0x08, BL_NONE);
            if (i == sel && focus) v_put(x + 1, r, 0x10, a, BL_HIDE);
        }
        line++;
    }

    Entry d = get(sel);
    int y0 = y + lh + 1, dh = rows - lh - 1;        /* oddelovac je na y0 - 1 */
    v_fill(x, y0 - 1, w, 1, '─', 0x08);
    nln = 0;
    add(d.syntax, strlen(d.syntax), 0x0F, false);
    if (d.params[0]) { add("Parametry:", 10, 0x0E, false); add_params(d.params, w - 2); }
    add_wrapped(d.desc, w - 2, 0x07);
    int first = nln + 1;
    if (d.example[0]) { add("Příklad:", 8, 0x0E, false); add_lines(doc_example(true), 0x07, true); }
    overflow = nln - scroll > dh;
    if (scroll > nln - dh) scroll = nln > dh ? nln - dh : 0;
    Lx s = { .lang = doc_lang() };
    if (s.lang == L_CSS && doc_example(true)[0] && !strchr(doc_example(true), '{')) s.depth = 1;     /* jen deklarace */
    for (int i = 0; i < nln; i++) {
        int r = i - scroll, len = strlen(ln[i].s);
        bool show = r >= 0 && r < dh;
        if (show) ui_scroll(SC_LINES + r, x + 1, y0 + r, w - 2, ln[i].s, ln[i].attr);       /* dlouhe roluje */
        if (i < first) continue;
        ln[i].s[len] = '\n';
        for (int p = 0, e, kind; p <= len; p = e) {
            e = lx_next(&s, ln[i].s, len + 1, p, &kind);
            if (show && len <= w - 2) for (int k = p; k < e && k < len; k++) v_put(x + 1 + k, y0 + r, ln[i].s[k], lx_color(kind) & 0x0F, BL_NONE);
        }
        ln[i].s[len] = 0;
    }
    for (int r = nln - scroll; r < dh; r++) if (r >= 0) ui_scroll(SC_LINES + r, x + 1, y0 + r, w - 2, "", 0x07);
    if (overflow || scroll) v_text(x + w - 16, y0 - 1, " Ctrl+\x18\x19 posun ", 0x0E, overflow ? BL_HIDE : BL_NONE);
}

void doc_session(Ses *s)
{
    int now = ses_int(s, book, 0, NBOOK - 1);
    for (book = 0; book < NBOOK; book++) {
        int a = ses_int(s, sel, 0, 9999), t = ses_int(s, top, 0, 9999), r = ses_int(s, scroll, 0, 9999);
        if (!s->load) continue;
        if (a && a >= count()) a = t = r = 0;       /* navod se mezitim zmenil */
        sel = a;
        top = t;
        scroll = r;
    }
    book = now;
}
