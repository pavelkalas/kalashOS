# Had: šipky řídí, Esc končí. Jídlo je červené.
W = 60
H = min(20, height() - 1)       # v terminálu pod editorem je méně místa
X0 = (width() - W) / 2          # hrací pole na střed
Y0 = (height() - H) / 2

func bod(p, znak, barva) {
    color(barva)
    put(X0 + p[0], Y0 + p[1], znak)
}

func na_hadovi(x, y) {
    for c in had {
        if c[0] == x and c[1] == y { return true }
    }
    return false
}

func nove_jidlo() {
    while true {
        let x = rnd(W - 2) + 1
        let y = rnd(H - 2) + 1
        if not na_hadovi(x, y) { return [x, y] }
    }
}

cls()
color(0x0B)
box(X0, Y0, W, H, "HAD")
R = H / 2
had = [[10, R], [9, R], [8, R]]
dx = 1
dy = 0
body = 0
jidlo = nove_jidlo()

while true {
    k = keyhit()
    if k == "ESC" { break }
    if k == "UP" and dy == 0 { dx = 0  ; dy = -1 }
    else if k == "DOWN" and dy == 0 { dx = 0  ; dy = 1 }
    else if k == "LEFT" and dx == 0 { dx = -1 ; dy = 0 }
    else if k == "RIGHT" and dx == 0 { dx = 1  ; dy = 0 }

    x = had[0][0] + dx
    y = had[0][1] + dy
    if x < 1 or y < 1 or x > W - 2 or y > H - 2 { break }
    if na_hadovi(x, y) { break }

    bod(had[0], "o", 0x0A)
    had = [[x, y]] + had
    bod(had[0], "O", 0x0E)
    if x == jidlo[0] and y == jidlo[1] {
        body += 10
        jidlo = nove_jidlo()
    } else {
        bod(pop(had), " ", 0x07)
    }
    bod(jidlo, "\x04", 0x0C)
    color(0x0F)
    put(X0 + 2, Y0 + H, "Body: " + body + "  Esc = konec")
    sleep(max(40, 120 - body / 5))
}
msg("Konec hry", "Body: " + body)
cls()
