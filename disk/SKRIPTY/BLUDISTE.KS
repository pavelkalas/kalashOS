# Bludiště 3D - raycasting v KalashScriptu
# Najdi všechny poklady a uteč zelenými dveřmi. Duchové umí projít zdí!
#
# Šipky = chůze a otáčení, W S = chůze, A D = úkroky, mezera = střelba,
# M = mapa, Esc = konec. Nejlepší je celá obrazovka: BLUDISTE, nebo Shift+F9.
#
# Jak to funguje: pro každý sloupec obrazovky se vyšle paprsek a jde se po
# políčkách mapy, dokud nenarazí na zeď. Čím dál zeď je, tím nižší sloupec.
# Jazyk umí jen celá čísla, proto 1 políčko = 256 a sinus 1 = 1024.

# ---- co si můžeš zkusit změnit ----
RYCHLOST = 850                  # chůze za sekundu, 256 = jedno políčko
OTACENI = 500                   # otáčení za sekundu, 1024 = celý kruh
DUCH = 150                      # rychlost duchů, v každé úrovni o něco víc
ZIVOTY = 3
ZVUK = true
SNIMEK = 20                     # ms na snímek, nejméně 10; méně = plynulejší

# ---- obrazovka ----
W = width()
R = height() - 1                # poslední řádek je pro stav hry
V = R * 2                       # výška v půlznacích, ty jsou čtvercové
S = W * 3 / 4                   # vzdálenost průmětny = zorný úhel
H = min(S, V * 5 / 4)           # totéž pro výšku, v nízkém okně jsou zdi nižší

SIN = [0, 100, 200, 297, 392, 483, 569, 650, 724, 792, 851, 903, 946, 980, 1004, 1019, 1024, 1024]
func sinus(a) {                 # celý kruh má 1024 dílků, v tabulce je každý šestnáctý
    a = (a % 1024 + 1024) % 1024
    let dole = a >= 512
    a = a % 512
    if a > 256 { a = 512 - a }
    let v = SIN[a / 16]
    v += (SIN[a / 16 + 1] - v) * (a % 16) / 16
    return dole ? -v : v
}

# ---- barvy zdí: 7 stupňů šera pro každý druh ----
# druhy: 1 kámen, 2 cihly, 3 modrá, 4 zavřené dveře, 5 otevřené dveře
ZED = [[]]
for b in [[7, 8], [12, 4], [9, 1], [13, 5], [10, 2]] {
    sv = b[0]
    tm = b[1]
    push(ZED, [["█", sv, sv], ["▓", tm * 16 + sv, sv], ["▒", tm * 16 + sv, sv],
               ["█", tm, tm], ["▓", tm, tm], ["▒", tm, tm], ["░", tm, tm]])
}

# ---- obrázky 8 x 8, tečka je průhledná ----
OBR = {
    duch: ["..####..", ".######.", "########", "#rr##rr#", "#rr##rr#", "########", "########", "#.##.##."],
    poklad: ["........", "........", ".zzzzzz.", "zhhhhhhz", "zzzbbzzz", "zhhbbhhz", "zhhhhhhz", "zzzzzzzz"],
    naboje: ["........", "........", "........", "..zzzz..", ".gggggg.", ".gzggzg.", ".gzggzg.", ".gggggg."],
}
BARVY = {"#": 15, r: 12, z: 14, h: 6, b: 15, g: 10}

# ---- stav hry (funkce mění jen proměnné, které už existují) ----
uroven = 1
zivoty = ZIVOTY
naboje = 0
body = 0
zbyva = 0                       # kolik pokladů chybí
blesk = 0                       # kolik ms ještě svítí výstřel
zasah = 0
ukaz_mapu = true
hotovo = false
konec = false
vpred = 0                       # současné rychlosti
stranou = 0
otaceni = 0
plan = []
dvere = 0
stisk = {}
duch_ms = 0                     # čas od posledního kroku duchů
ms = SNIMEK                     # jak dlouho trval poslední snímek
veci = []                       # duchové, poklady a náboje
hloubka = array(W, 0)           # vzdálenost zdi v každém sloupci
N = 0                           # šířka bludiště
mapa = []
smer = 0                        # kam se hráč dívá, 0 až 1023
px = 0                          # kde stojí
py = 0

# ---- stavba bludiště ----
func postav() {
    mapa = array(N * N, 1)
    let p = N + 1
    let cesta = [p]
    mapa[p] = 0
    while len(cesta) {          # z posledního políčka náhodně dál, ve slepé uličce zpět
        p = cesta[-1]
        let kam = []
        for d in [1, -1, N, -N] {
            let q = p + d * 2
            if q > N and q < N * N - N and q % N > 0 and q % N < N - 1 {
                if mapa[q] { push(kam, d) }
            }
        }
        if len(kam) {
            d = kam[rnd(len(kam))]
            mapa[p + d] = 0
            mapa[p + d * 2] = 0
            push(cesta, p + d * 2)
        } else { pop(cesta) }
    }
    for i = 1 to N * 2 {        # pár průchodů navíc, ať se dá před duchy utíkat
        p = (rnd(N - 2) + 1) * N + rnd(N - 2) + 1
        let vodorovne = not mapa[p - 1] and not mapa[p + 1] and mapa[p - N] and mapa[p + N]
        let svisle = not mapa[p - N] and not mapa[p + N] and mapa[p - 1] and mapa[p + 1]
        if vodorovne or svisle { mapa[p] = 0 }
    }
    for i = 0 to N * N - 1 { if mapa[i] { mapa[i] = (i % N / 5 + i / N / 5) % 3 + 1 } }
    dvere = N * N - N - 1       # vpravo dole v obvodové zdi
    mapa[dvere] = 4
}

func misto() {                  # náhodné políčko dál od hráče
    while true {
        let x = rnd(N / 2) * 2 + 1
        let y = rnd(N / 2) * 2 + 1
        if abs(x * 256 - px) + abs(y * 256 - py) > 1200 { return [x * 256 + 128, y * 256 + 128] }
    }
}

func pridej(druh, kolik) {
    for i = 1 to kolik {
        let m = misto()
        push(veci, {druh: druh, x: m[0], y: m[1], hl: 0, bok: 0})
    }
}

func nova_uroven() {
    N = min(9 + uroven * 2, 23)
    px = 384
    py = 384
    vpred = 0
    stranou = 0
    otaceni = 0
    postav()
    smer = mapa[N + 2] ? 256 : 0    # začni pohledem do chodby, ne do zdi
    veci = []
    zbyva = 2 + uroven
    pridej("poklad", zbyva)
    pridej("duch", 1 + uroven)
    pridej("naboje", 1 + uroven / 2)
    naboje += 6
    plan = []                   # mapka: dva řádky bludiště na jeden řádek znaků
    for y = 0 to N - 1 step 2 {
        let r = ""
        for x = 0 to N - 1 {
            let a = mapa[y * N + x]
            let b = y + 1 < N ? mapa[y * N + N + x] : 0
            r += a ? (b ? "█" : "▀") : (b ? "▄" : " ")
        }
        push(plan, r)
    }
}

# ---- kreslení ----
func paprsky() {
    let cx = sinus(smer + 256)  # kosinus
    let cy = sinus(smer)
    let mx0 = px / 256
    let my0 = py / 256
    let fx = px % 256
    let fy = py % 256
    for s = 0 to W - 1 {
        let k = (s * 2 - W) * 683 / W                   # poloha sloupce, 683 / 1024 = zorný úhel
        let rx = cx - cy * k / 1024
        let ry = cy + cx * k / 1024
        let ddx = rx ? abs(262144 / rx) : 999999        # o kolik paprsek naroste na 1 políčko
        let ddy = ry ? abs(262144 / ry) : 999999
        let kx = rx < 0 ? -1 : 1
        let ky = ry < 0 ? -N : N
        let sx = (rx < 0 ? fx : 256 - fx) * ddx / 256
        let sy = (ry < 0 ? fy : 256 - fy) * ddy / 256
        let p = my0 * N + mx0
        let d = 0
        let strana = 0
        while not mapa[p] {
            if sx < sy { d = sx ; sx += ddx ; p += kx ; strana = 0 }
            else { d = sy ; sy += ddy ; p += ky ; strana = 1 }
        }
        d = max(d, 20)
        hloubka[s] = d

        let v = H * 256 / d                             # výška zdi v půlznacích
        let od = (V - v) / 2
        let po = od + v
        if v >= V { od = 0 ; po = V }
        let druh = mapa[p]
        let sero = min(6, d / 450 + strana)
        let z = ZED[druh][sero]
        color(z[1])
        fill(s, (od + 1) / 2, 1, po / 2 - (od + 1) / 2, z[0])
        color(z[2])
        if od % 2 { put(s, od / 2, "▄") }               # půlznak na okraji = dvojnásobná přesnost
        if po % 2 { put(s, po / 2, "▀") }

        if v > 24 and druh != 1 {                       # zblízka jsou vidět spáry cihel
            let u = strana ? px + d * rx / 1024 : py + d * ry / 1024
            let horni = (V - v) / 2
            let tm = ZED[druh][min(6, sero + 3)]
            color(tm[1])
            for i = 0 to 5 {
                let y0 = (horni + v * i / 6) / 2
                let y1 = (horni + v * (i + 1) / 6) / 2
                if (u + i % 2 * 64) % 128 < 9 { if y1 > 0 and y0 < R { fill(s, max(0, y0), 1, min(R, y1) - max(0, y0), tm[0]) } }
                else if i and y0 >= 0 and y0 < R { put(s, y0, tm[0]) }
            }
        }
    }
}

func dal(a, b) { return a.hl > b.hl }

func postavy() {
    let cx = sinus(smer + 256)
    let cy = sinus(smer)
    for o in veci {
        let dx = o.x - px
        let dy = o.y - py
        o.hl = (dx * cx + dy * cy) / 1024               # hloubka a odchylka od středu pohledu
        o.bok = (dy * cx - dx * cy) / 1024
    }
    if len(veci) > 1 { veci = sort(veci, "dal") }       # nejdřív vzdálené
    for o in veci {
        if o.hl < 60 { continue }
        let v = H * 256 / o.hl
        let dno = (V + v) / 2
        if o.druh != "duch" { v = v / 2 }
        else { dno -= v / 8 + sinus(ticks() * 2 / 3) * v / 16384 }      # duch se vznáší
        let x0 = W / 2 + o.bok * S / o.hl - v / 2
        if x0 >= W or x0 + v <= 0 { continue }
        let obr = OBR[o.druh]
        for s = max(0, x0) to min(W - 1, x0 + v - 1) {
            if o.hl >= hloubka[s] { continue }
            let tx = (s - x0) * 8 / v
            for i = 0 to 7 {
                let t = obr[i][tx]
                if t == "." { continue }
                let y0 = max(0, (dno - v + v * i / 8) / 2)
                let y1 = min(R, (dno - v + v * (i + 1) / 8) / 2)
                color(t == "#" and o.hl > 1200 ? (o.hl > 2200 ? 8 : 7) : BARVY[t])
                if y1 > y0 { fill(s, y0, 1, y1 - y0, "█") }
            }
        }
    }
}

func kresli() {
    frame(1)                    # od teď se kreslí potají, frame(0) ukáže celý snímek
    color(0x01)
    fill(0, 0, W, R / 4, "░")
    fill(0, R / 4, W, R / 2 - R / 4, " ")
    color(0x08)
    fill(0, R / 2, W, R / 8, " ")
    fill(0, R / 2 + R / 8, W, R / 5, "░")
    fill(0, R / 2 + R / 8 + R / 5, W, R, "▒")
    paprsky()
    postavy()

    let x = W / 2
    color(blesk ? 0x0E : 0x0F)
    put(x, R / 2, blesk ? "*" : "+")
    if blesk {
        color(0x0E)
        put(x - 1, R - 4, "\\│/")
        blesk = max(0, blesk - ms)
    }
    color(0x87)
    put(x - 1, R - 3, "│ │")
    put(x - 2, R - 2, "┌┘ └┐")
    put(x - 2, R - 1, "│   │")

    if ukaz_mapu {
        color(0x1B)
        for i = 0 to len(plan) - 1 { put(W - N - 1, i, plan[i]) }
        for o in veci {
            color(o.druh == "duch" ? 0x1F : o.druh == "poklad" ? 0x1E : 0x1A)
            put(W - N - 1 + o.x / 256, o.y / 512, o.druh == "duch" ? "d" : o.druh == "poklad" ? "$" : "n")
        }
        color(0x1C)
        put(W - N - 1 + px / 256, py / 512, "\x1A\x19\x1B\x18"[(smer + 128) % 1024 / 256])
    }
    color(zasah ? 0x4F : 0x1F)
    zasah = max(0, zasah - ms)
    put(0, R, pad(" Úroveň " + uroven + "   Životy " + repeat("\x03", zivoty) + "   Poklady zbývá " + zbyva
        + "   Náboje " + naboje + "   Body " + body + (zbyva ? "" : "   DVEŘE JSOU OTEVŘENÉ!"), W))
    if W > 110 { put(W - 30, R, "mezera střílí  M mapa  Esc") }
    frame(0)
}

# ---- pravidla ----
func krok(dx, dy) {             # každý směr zvlášť, aby se dalo klouzat podél zdi
    let x = px + dx + (dx > 0 ? 70 : -70)
    let p = py / 256 * N + x / 256
    if not mapa[p] { px += dx }
    else if p == dvere and not zbyva { hotovo = true }
    let y = py + dy + (dy > 0 ? 70 : -70)
    if not mapa[y / 256 * N + px / 256] { py += dy }
}

func hraj(tony, ms) {           # tóny se hrají na pozadí, hra na ně nečeká
    if not ZVUK { return }
    sound(0)                    # nový zvuk přeruší předchozí
    for t in tony { sound(t, ms) }
}

func vystrel() {
    if not naboje { return }
    naboje -= 1
    hraj([900, 600, 350], 20)
    blesk = 100
    let cil = -1
    for i = 0 to len(veci) - 1 {                        # nejbližší duch u středu, který není za zdí
        let o = veci[i]
        if o.druh == "duch" and o.hl > 60 and o.hl < hloubka[W / 2] and abs(o.bok) < 90 { cil = i }
    }
    if cil >= 0 { pop(veci, cil) ; body += 50 ; hraj([700, 500, 900, 300, 150], 40) }
}

func ozij() {                   # duchové a sbírání věcí
    let v = 0
    duch_ms += ms
    if duch_ms >= 40 {          # po větších krocích, malé by se zaokrouhlily na nulu
        v = (DUCH + uroven * 25) * duch_ms / 1000
        duch_ms = 0
    }
    let i = 0
    while i < len(veci) {
        let o = veci[i]
        let dx = px - o.x
        let dy = py - o.y
        let daleko = abs(dx) + abs(dy)
        if o.druh == "duch" {
            if daleko < 2500 and daleko > 0 {
                o.x += dx * v / daleko
                o.y += dy * v / daleko
            }
            if daleko < 130 {
                zivoty -= 1
                hraj([220, 160, 110, 80], 90)
                zasah = 400
                let m = misto()
                o.x = m[0]
                o.y = m[1]
            }
        } else if daleko < 150 {
            if o.druh == "poklad" {
                zbyva -= 1
                body += 100
                hraj([660, 880, 1320], 60)
                if not zbyva { mapa[dvere] = 5 ; hraj([523, 659, 784, 1047], 120) }
            } else { naboje += 8 ; hraj([440, 550], 50) }
            pop(veci, i)
            continue
        }
        i += 1
    }
}

func drzi(a, b) {               # drží se jedna z kláves? krátké ťuknutí mezi snímky je v "stisk"
    return keydown(a) or keydown(b) or has(stisk, a) or has(stisk, b)
}

# ---- hra ----
if R < 10 or W < 40 {
    print("Tady je málo místa, spusť hru přes celou obrazovku (Shift+F9).")
    exit()
}
cursor(0)
nova_uroven()

while zivoty > 0 and not konec {
    t = ticks()
    stisk = {}
    k = keyhit()
    while k != "" {
        if k == "ESC" { konec = true }
        else if k == " " { vystrel() }
        else if k == "m" { ukaz_mapu = not ukaz_mapu }
        else { stisk[k] = true }
        k = keyhit()
    }
    # dokud se klávesa drží, rychlost roste k plné; po puštění hned klesne
    vpred += ((drzi("UP", "w") - drzi("DOWN", "s")) * RYCHLOST - vpred) / 2
    stranou += ((drzi("d", "D") - drzi("a", "A")) * RYCHLOST - stranou) / 2
    otaceni += ((drzi("RIGHT", "RIGHT") - drzi("LEFT", "LEFT")) * OTACENI - otaceni) / 2
    smer = (smer + otaceni * ms / 1000 + 1024) % 1024
    c = sinus(smer + 256)
    s = sinus(smer)
    vp = vpred * ms / 1000      # stejná rychlost na pomalém i rychlém počítači
    st = stranou * ms / 1000
    krok((vp * c - st * s) / 1024, (vp * s + st * c) / 1024)
    ozij()
    if hotovo {
        body += 200
        uroven += 1
        hotovo = false
        hraj([523, 523, 659, 784, 659, 784, 1047], 110)
        msg("Bludiště 3D", "Jsi venku! Body: " + body + "\nTeď úroveň " + uroven + ", bude větší a duchů přibude.")
        nova_uroven()
    }
    kresli()
    sleep(max(10, SNIMEK - (ticks() - t)))
    ms = max(10, min(100, ticks() - t))
}
msg("Bludiště 3D", (zivoty > 0 ? "Konec hry." : "Duchové tě dostali!") + "\nÚroveň " + uroven + ", body: " + body)
cls()
