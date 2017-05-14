# Seznam úkolů uložený v souboru UKOLY.JSN
SOUBOR = "UKOLY.JSN"

func uloz() { write(SOUBOR, json_text(ukoly)) }

func popis(u) { return (u.hotovo ? "[x] " : "[ ] ") + u.co }

ukoly = exists(SOUBOR) ? json_parse(read(SOUBOR)) : []

while true {
    hotovo = 0
    for u in ukoly { hotovo += u.hotovo }
    v = menu(format("ÚKOLY {}/{}", hotovo, len(ukoly)), ["+ přidat"] + map(ukoly, "popis"))
    if v < 0 { break }
    if v == 0 {
        co = trim(input("Nový úkol: "))
        if co != "" { push(ukoly, {co: co, hotovo: 0}) }
    } else {
        u = ukoly[v - 1]
        akce = menu(u.co, [u.hotovo ? "Vrátit mezi nehotové" : "Označit jako hotové", "Smazat", "Zpět"])
        if akce == 0 { u.hotovo = not u.hotovo }
        if akce == 1 { pop(ukoly, v - 1) }
    }
    uloz()
}
print("Úkolů:", len(ukoly))
