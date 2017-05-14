# Síťové nástroje: ping, DNS, stránka jako text, stažení souboru
func zeptej(vyzva, vychozi) {
    let s = trim(input(vyzva + " [" + vychozi + "]: "))
    return s == "" ? vychozi : s
}

func odezva() {
    let server = zeptej("Server", "example.com")
    print(server, "má adresu", resolve(server))
    let casy = []
    for i = 1 to 4 {
        let ms = ping(server)
        print(format("  {}. pokus: {}", i, ms < 0 ? "bez odpovědi" : ms + " ms"))
        if ms >= 0 { push(casy, ms) }
        sleep(300)
    }
    if len(casy) { print("Průměr", sum(casy) / len(casy), "ms") }
}

# velmi jednoduchý převod HTML na text
func text_stranky(html) {
    let vysledek = ""
    for kus in split(html, "<") {
        let konec = find(kus, ">")
        let t = trim(konec < 0 ? kus : sub(kus, konec + 1))
        if t != "" and not starts(kus, "style") and not starts(kus, "script") { vysledek += t + "\n" }
    }
    return vysledek
}

func stranka() {
    let radky = split(text_stranky(http_get(zeptej("Adresa", "https://example.com/"))), "\n")
    for r in slice(radky, 0, 30) { print(r) }
    if len(radky) > 30 { print("... a dalších", len(radky) - 30, "řádků") }
}

func stahni() {
    let url = zeptej("Adresa", "https://example.com/")
    let soubor = zeptej("Uložit jako", "STAZENO.HTM")
    print("Uloženo", download(url, soubor), "bajtů do", soubor)
}

volby = ["Ping a DNS", "Zobrazit stránku jako text", "Stáhnout soubor", "Moje adresa IP", "Konec"]
while true {
    v = menu("SÍŤ", volby)
    if v < 0 or v == 4 { break }
    color(0x0E)
    print(volby[v])
    color()
    try {
        if v == 0 { odezva() }
        if v == 1 { stranka() }
        if v == 2 { stahni() }
        if v == 3 { print("Moje adresa je", ip()) }
    } catch chyba {
        color(0x0C)
        print("Nepovedlo se:", chyba)
        color()
    }
    print("Klávesa = zpět do nabídky")
    key()
}
