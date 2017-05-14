/* Navod ke KalashScriptu v prave polovine editoru (F6).
 * Tabulku cte i tools/test.py: overi, ze jsou popsane vsechny funkce,
 * a kazdy priklad spusti. Priklady proto musi fungovat samy o sobe. */
#include "kernel.h"

typedef struct { const char *group, *name, *syntax, *params, *desc, *example; } Doc;

static const Doc docs[] = {
/* DOCS */
{ "Základy jazyka", "promenne", "jmeno = hodnota", "",
  "Proměnná vznikne prvním přiřazením. Hodnota je celé číslo, text, pole nebo null. Zkrácené zápisy: += -= *= /= %=. Pomocí let vznikne ve funkci vždy místní proměnná.",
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
{ "Obrazovka", "width", "width()", "", "Počet sloupců obrazovky (150, v textovém režimu 80).", "print(repeat(\"-\", width() - 1))\n" },
{ "Obrazovka", "height", "height()", "", "Počet použitelných řádků obrazovky.", "print(\"řádků:\", height())\n" },
{ "Obrazovka", "cursor", "cursor(zapnout)", "zapnout   1 nebo 0", "Ukáže nebo skryje blikající kurzor.", "cursor(1)\nsleep(300)\ncursor(0)\n" },
{ "Obrazovka", "msg", "msg(titulek, text)", "titulek, text   \\n v textu zalomí řádek",
  "Okno se zprávou, čeká na potvrzení.", "msg(\"Hotovo\", \"Vše proběhlo\\nv pořádku.\")\n" },
{ "Obrazovka", "ask", "ask(titulek, otazka)", "titulek, otazka   texty",
  "Okno s volbou Ano/Ne. Vrátí 1 pro Ano, jinak 0.", "if ask(\"Dotaz\", \"Pokračovat?\") {\n    print(\"jedeme dál\")\n}\n" },

{ "Vstup a čas", "input", "input(vyzva)", "vyzva   nepovinný text před zadáním",
  "Načte řádek z klávesnice jako text. Číslo z něj udělá int.", "jmeno = input(\"Jméno: \")\nprint(\"Ahoj \" + jmeno)\n" },
{ "Vstup a čas", "key", "key()", "", "Počká na klávesu a vrátí ji jako text: \"a\", \"ENTER\", \"ESC\", \"UP\", \"DOWN\", \"LEFT\", \"RIGHT\", \"F1\" a podobně.",
  "print(\"Stiskni klávesu\")\nk = key()\nprint(\"byla to\", k)\n" },
{ "Vstup a čas", "keyhit", "keyhit()", "", "Jako key, ale nečeká. Když nic není stisknuté, vrátí \"\".",
  "n = 0\nwhile n < 20 and keyhit() == \"\" {\n    n += 1\n    sleep(50)\n}\nprint(\"konec\", n)\n" },
{ "Vstup a čas", "sleep", "sleep(ms)", "ms   milisekundy, přesnost 10 ms", "Počká zadanou dobu.", "for i = 3 to 1 step -1 {\n    print(i)\n    sleep(200)\n}\n" },
{ "Vstup a čas", "date", "date()", "", "Dnešní datum jako text DD.MM.RRRR.", "print(\"Dnes je\", date())\n" },
{ "Vstup a čas", "time", "time()", "", "Čas jako text HH:MM:SS.", "print(sub(time(), 0, 5))\n" },
{ "Vstup a čas", "ticks", "ticks()", "", "Milisekundy od startu systému. Rozdíl dvou hodnot změří, jak dlouho něco trvalo.",
  "t = ticks()\nfor i = 1 to 5000 { }\nprint(\"trvalo\", ticks() - t, \"ms\")\n" },

{ "Texty", "len", "len(x)", "x   text nebo pole", "Počet znaků textu nebo prvků pole.", "print(len(\"ahoj\"), len([1, 2]))\n" },
{ "Texty", "str", "str(x)", "x   cokoli", "Převede hodnotu na text.", "s = str(42)\nprint(s + s)\n" },
{ "Texty", "int", "int(text)", "text   číslo zapsané jako text", "Převede text na číslo. Když to číslo není, vrátí null.",
  "n = int(\"42\")\nprint(n + 1)\nif int(\"abc\") == null { print(\"to není číslo\") }\n" },
{ "Texty", "type", "type(x)", "x   cokoli", "Druh hodnoty: \"číslo\", \"text\", \"pole\" nebo \"null\".", "print(type(5), type(\"a\"), type([]))\n" },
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

{ "Pole a čísla", "push", "push(pole, a, b, ...)", "a, b   přidávané hodnoty", "Přidá prvky na konec pole a vrátí novou délku.",
  "p = []\npush(p, \"a\", \"b\")\nprint(p)\n" },
{ "Pole a čísla", "pop", "pop(pole, index)", "index   nepovinný, jinak poslední prvek", "Odebere prvek a vrátí ho.",
  "p = [1, 2, 3]\nprint(pop(p), pop(p, 0), p)\n" },
{ "Pole a čísla", "array", "array(pocet, hodnota)", "pocet     počet prvků\nhodnota   nepovinná, jinak 0", "Vytvoří pole dané délky.",
  "p = array(5, 0)\np[2] = 7\nprint(p)\n" },
{ "Pole a čísla", "sort", "sort(pole)", "pole   samá čísla, nebo samé texty", "Vrátí nové seřazené pole, původní nezmění.", "print(sort([3, 1, 2]))\n" },
{ "Pole a čísla", "abs", "abs(n)", "n   číslo", "Absolutní hodnota.", "print(abs(-5))\n" },
{ "Pole a čísla", "min", "min(a, b, ...)", "a, b   čísla", "Nejmenší z čísel.", "print(min(4, 2, 8))\n" },
{ "Pole a čísla", "max", "max(a, b, ...)", "a, b   čísla", "Největší z čísel.", "print(max(4, 2, 8))\n" },
{ "Pole a čísla", "rnd", "rnd(n)", "n   kladné číslo", "Náhodné číslo od 0 do n-1.", "print(\"Kostka:\", rnd(6) + 1)\n" },

{ "Soubory", "read", "read(soubor)", "soubor   cesta, nejvýš 1 MB", "Vrátí obsah souboru jako text s konci řádků \\n. Když soubor chybí, skript skončí chybou.",
  "write(\"TMP.TXT\", \"jedna\\ndva\")\nfor radek in split(read(\"TMP.TXT\"), \"\\n\") {\n    print(radek)\n}\nremove(\"TMP.TXT\")\n" },
{ "Soubory", "write", "write(soubor, text)", "soubor   cesta\ntext     obsah", "Zapíše soubor. Existující přepíše bez ptaní!",
  "write(\"TMP.TXT\", \"ahoj\\n\")\nprint(size(\"TMP.TXT\"))\nremove(\"TMP.TXT\")\n" },
{ "Soubory", "append", "append(soubor, text)", "soubor   cesta\ntext     co se připíše", "Připíše na konec. Když soubor neexistuje, vytvoří ho.",
  "append(\"DENIK.TXT\", date() + \" zápis\\n\")\nprint(read(\"DENIK.TXT\"))\n" },
{ "Soubory", "exists", "exists(cesta)", "cesta   soubor nebo adresář", "Vrátí 1, když cesta existuje, jinak 0.", "if not exists(\"NENI.TXT\") { print(\"nemám ho\") }\n" },
{ "Soubory", "isdir", "isdir(cesta)", "cesta   soubor nebo adresář", "Vrátí 1 pro adresář, jinak 0.", "print(isdir('\\'))\n" },
{ "Soubory", "size", "size(soubor)", "soubor   cesta", "Velikost v bajtech.", "write(\"TMP.TXT\", \"12345\")\nprint(size(\"TMP.TXT\"), \"bajtů\")\nremove(\"TMP.TXT\")\n" },
{ "Soubory", "remove", "remove(soubor)", "soubor   cesta", "Smaže soubor bez ptaní. Adresář smaže run(\"RD jmeno\").",
  "write(\"TMP.TXT\", \"\")\nif ask(\"Smazat\", \"Opravdu?\") or true { remove(\"TMP.TXT\") }\n" },
{ "Soubory", "mkdir", "mkdir(adresar)", "adresar   cesta", "Vytvoří adresář.", "if not exists(\"DATA\") { mkdir(\"DATA\") }\n" },
{ "Soubory", "files", "files(maska)", "maska   nepovinný adresář nebo maska", "Pole názvů souborů a adresářů.",
  "for f in files('\\*.*') {\n    print(pad(f, 14), isdir('\\' + f))\n}\n" },
{ "Soubory", "cwd", "cwd()", "", "Aktuální adresář.", "print(cwd())\n" },

{ "Systém", "run", "run(prikaz)", "prikaz   text jako v terminálu", "Provede příkaz terminálu nebo jiný skript. Seznam příkazů je dole v této nabídce.",
  "run(\"VER\")\nrun('DIR \\ /W')\n" },
{ "Systém", "output", "output(prikaz)", "prikaz   text jako v terminálu", "Provede příkaz a jeho výpis vrátí jako text.",
  "s = output(\"MEM\")\nprint(\"řádků:\", len(split(s, \"\\n\")))\n" },
{ "Systém", "args", "args()", "", "Pole parametrů, se kterými byl skript spuštěn. Například RUN SKRIPT a b vrátí [a, b].",
  "a = args()\nif len(a) == 0 { print(\"bez parametrů\") }\nfor x in a { print(x) }\n" },
{ "Systém", "user", "user()", "", "Jméno přihlášeného uživatele.", "print(\"Ahoj\", user())\n" },
{ "Systém", "exit", "exit()", "", "Ihned ukončí skript.", "print(\"konec\")\nexit()\nprint(\"sem se nedojde\")\n" },

{ "Hotové příklady", "menu", "nabídka ovládaná šipkami", "", "Vypíše položky, šipkami se vybírá a Enter potvrdí.",
  "volby = [\"Nová hra\", \"Nastavení\", \"Konec\"]\nv = 0\ncls()\nbox(2, 1, 24, len(volby) + 2, \"MENU\")\nwhile true {\n    for i = 0 to len(volby) - 1 {\n        if i == v { color(0x2F) } else { color() }\n        put(4, 2 + i, pad(volby[i], 20))\n    }\n    k = key()\n    if k == \"UP\" and v > 0 { v -= 1 }\n    if k == \"DOWN\" and v < len(volby) - 1 { v += 1 }\n    if k == \"ENTER\" { break }\n}\ncolor()\nat(0, 8)\nprint(\"Vybráno:\", volby[v])\n" },
{ "Hotové příklady", "prubeh", "ukazatel průběhu", "", "Pruh, který se postupně plní.",
  "for i = 0 to 20 {\n    at(0, 10)\n    out(\"[\" + repeat(\"#\", i) + repeat(\".\", 20 - i) + \"] \" + i * 5 + \" %\")\n    sleep(30)\n}\nprint()\n" },
{ "Hotové příklady", "statistika", "součet velikostí souborů", "", "Projde aktuální adresář a sečte velikosti souborů.",
  "celkem = 0\nn = 0\nfor f in files() {\n    if isdir(f) { continue }\n    print(pad(f, 14) + pad(size(f), -9))\n    celkem += size(f)\n    n += 1\n}\nprint(n, \"souborů,\", celkem, \"bajtů\")\n" },
{ "Hotové příklady", "animace", "rolující text", "", "Dlouhý text posouvá na jednom řádku, dokud nestisknete klávesu.",
  "t = \"Tohle je dlouhý text, který se posouvá zprava doleva.     \"\ncls()\nwhile keyhit() == \"\" {\n    put(5, 3, sub(t, 0, 30))\n    t = sub(t, 1) + t[0]\n    sleep(80)\n}\n" },
/* KONEC */
};
#define NDOC ((int)(sizeof docs / sizeof *docs))

static int  sel, top, scroll;                       /* vybrana polozka, posun seznamu, posun popisu */
static bool overflow;

static int count(void)
{
    static int n;
    const char *a, *b, *c;
    if (!n) for (n = NDOC; shell_cmd_info(n - NDOC, &a, &b, &c); n++) { }
    return n;
}

/* za tabulkou pokracuji prikazy terminalu primo ze shellu */
static Doc get(int i)
{
    static char ex[48];
    if (i < NDOC) return docs[i];
    Doc d = { "Příkazy terminálu", "", "", "", "", ex };
    shell_cmd_info(i - NDOC, &d.name, &d.syntax, &d.desc);
    d.params = "[ ] = nepovinná část,  | = jedna z možností";
    snprintf(ex, sizeof ex, "run(\"%s\")\n", d.name);
    return d;
}

static bool wordch(u8 c) { return isdig(c) || c == '_' || toup(c) != tolow(c); }

void doc_find(const char *word, int len)
{
    for (int i = 0; len && i < count(); i++) {
        Doc d = get(i);
        if ((int)strlen(d.name) != len) continue;
        int k = 0;                                  /* prikazy terminalu bez ohledu na velikost */
        while (k < len && (i < NDOC ? d.name[k] == word[k] : toup(word[k]) == (u8)d.name[k])) k++;
        if (k == len) { sel = i; scroll = 0; return; }
    }
}

const char *doc_example(bool script) { return script || sel < NDOC ? get(sel).example : get(sel).name; }

bool doc_key(int k)
{
    int n = count(), page = (SCR_H - 3) / 3 - 1, old = sel;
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

void doc_draw(int x, int w, bool focus, bool script)
{
    int rows = SCR_H - 3, lh = rows / 3, n = count(), line = 0, sel_line = 0, total = 0;
    u8 fr = focus ? 0x0F : 0x08;
    const char *g = "";
    for (int i = 0; i < n; i++) {                   /* seznam ma navic radky s nazvy skupin */
        const char *gi = get(i).group;
        if (strcmp(g, gi)) { g = gi; total++; }
        if (i == sel) sel_line = total;
        total++;
    }
    if (sel_line - 1 < top) top = sel_line - 1;     /* at je videt i nadpis skupiny */
    if (sel_line >= top + lh) top = sel_line - lh + 1;

    v_fill(x, 1, w, rows, ' ', 0x07);
    ui_frame(x, 1, w, rows, fr, "KalashScript - návod", focus ? 0x30 : 0x07, true);
    g = "";
    for (int i = 0; i < n; i++) {
        Doc d = get(i);
        if (strcmp(g, d.group)) {
            g = d.group;
            if (line >= top && line < top + lh) v_text(x + 2, 2 + line - top, g, 0x0E, BL_NONE);
            line++;
        }
        if (line >= top && line < top + lh) {
            int y = 2 + line - top;
            u8 a = i != sel ? 0x07 : focus ? 0x30 : 0x70;
            v_fill(x + 1, y, w - 2, 1, ' ', a);
            v_text(x + 4, y, d.name, i == sel ? a : 0x0B, BL_NONE);
            for (int k = 0; d.syntax[k] && x + 16 + k < x + w - 2; k++) v_put(x + 16 + k, y, d.syntax[k], i == sel ? a : 0x08, BL_NONE);
            if (i == sel && focus) v_put(x + 2, y, 0x10, a, BL_HIDE);
        }
        line++;
    }

    Doc d = get(sel);
    int y0 = 3 + lh, dh = rows - lh - 3;            /* oddelovac je na y0 - 1 */
    for (int i = 1; i < w - 1; i++) v_put(x + i, y0 - 1, '─', fr, BL_NONE);
    nln = 0;
    add(d.syntax, strlen(d.syntax), 0x0F, false);
    if (d.params[0]) { add("Parametry:", 10, 0x0E, false); add_params(d.params, w - 4); }
    add_wrapped(d.desc, w - 4, 0x07);
    add("Příklad:", 8, 0x0E, false);
    add_lines(doc_example(script), 0x07, true);
    overflow = nln - scroll > dh;
    if (scroll > nln - dh) scroll = nln > dh ? nln - dh : 0;
    for (int r = 0; r < dh; r++) {
        int i = r + scroll;
        const char *s = i < nln ? ln[i].s : "";
        int len = strlen(s);
        ui_scroll(SC_LINES + r, x + 2, y0 + r, w - 4, s, i < nln ? ln[i].attr : 0x07);  /* dlouhe roluje */
        if (i < nln && ln[i].code && len <= w - 4)
            for (int k = 0; k < len; k++) v_put(x + 2 + k, y0 + r, s[k], code_color(s, len, k) & 0x0F, BL_NONE);
    }
    if (overflow || scroll) v_text(x + w - 20, 1 + rows - 1, " Ctrl+\x18\x19 posun ", 0x0E, overflow ? BL_HIDE : BL_NONE);
}
