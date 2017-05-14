# Piškvorky 3 x 3 proti počítači: šipky, Enter, Esc končí
RADY = [[0, 1, 2], [3, 4, 5], [6, 7, 8], [0, 3, 6], [1, 4, 7], [2, 5, 8], [0, 4, 8], [2, 4, 6]]
X0 = width() / 2 - 9
Y0 = max(0, height() / 2 - 5)

func vyhral(kdo) {
    for r in RADY { if pole[r[0]] == kdo and pole[r[1]] == kdo and pole[r[2]] == kdo { return true } }
    return false
}

func volna() {
    let v = []
    for i = 0 to 8 { if pole[i] == " " { push(v, i) } }
    return v
}

func kresli(kurzor) {
    color(0x0B)
    box(X0, Y0, 19, 9, "PIŠKVORKY")
    for i = 0 to 8 {
        color(i == kurzor ? 0x2F : pole[i] == "X" ? 0x0E : 0x0C)
        put(X0 + 2 + i % 3 * 5, Y0 + 2 + i / 3 * 2, "  " + pole[i] + "  ")
    }
    color()
}

# vyhrát, jinak zabránit výhře, jinak střed, jinak náhodně
func tah_pocitace() {
    for kdo in ["O", "X"] {
        for i in volna() {
            pole[i] = kdo
            let konec = vyhral(kdo)
            pole[i] = " "
            if konec { return i }
        }
    }
    if pole[4] == " " { return 4 }
    return volna()[rnd(len(volna()))]
}

skore = {ty: 0, pocitac: 0, remiza: 0}
while true {
    cls()
    pole = array(9, " ")
    kde = 4
    vitez = "remiza"
    while len(volna()) {
        kresli(kde)
        k = key()
        if k == "ESC" { cls()  ; print("Skóre:", skore)  ; exit() }
        if k == "LEFT" and kde % 3 > 0 { kde -= 1 }
        if k == "RIGHT" and kde % 3 < 2 { kde += 1 }
        if k == "UP" and kde > 2 { kde -= 3 }
        if k == "DOWN" and kde < 6 { kde += 3 }
        if k != "ENTER" or pole[kde] != " " { continue }
        pole[kde] = "X"
        if vyhral("X") { vitez = "ty"  ; break }
        if len(volna()) == 0 { break }
        pole[tah_pocitace()] = "O"
        if vyhral("O") { vitez = "pocitac"  ; break }
    }
    kresli(-1)
    skore[vitez] += 1
    if not ask("Konec hry", (vitez == "ty" ? "Vyhráváš!" : vitez == "remiza" ? "Remíza." : "Vyhrál počítač.") + "\nHrát znovu?") { break }
}
cls()
print("Skóre:", skore)
