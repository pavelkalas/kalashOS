# Velké digitální hodiny, libovolná klávesa končí
TVARY = ["#### ## ## ####", "  #  #  #  #  #", "###  #####  ###", "###  ####  ####", "# ## ####  #  #",
         "####  ###  ####", "####  #### ####", "###  #  #  #  #", "#### ##### ####", "#### ####  ####"]
DNY = ["pondělí", "úterý", "středa", "čtvrtek", "pátek", "sobota", "neděle"]
X0 = (width() - 58) / 2
Y0 = max(0, (height() - 8) / 2)

func cislice(c, x) {
    for i = 0 to 14 {
        color(TVARY[c][i] == "#" ? 0xAA : 0x00)
        put(x + i % 3 * 2, Y0 + i / 3, "  ")
    }
}

cls()
minule = -1
while keyhit() == "" {
    t = now()
    if t.sekunda != minule {
        minule = t.sekunda
        x = X0
        for n in [t.hodina, t.minuta, t.sekunda] {
            cislice(n / 10, x)
            cislice(n % 10, x + 8)
            x += 22
        }
        for x in [X0 + 17, X0 + 39] {
            color(t.sekunda % 2 ? 0xAA : 0x00)
            put(x, Y0 + 1, "  ")
            put(x, Y0 + 3, "  ")
        }
        color(0x0F)
        put(X0, Y0 + 6, center(format("{} {}. {}. {}", DNY[t.tyden - 1], t.den, t.mesic, t.rok), 58))
    }
    sleep(50)
}
color()
cls()
