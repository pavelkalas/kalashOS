# Ukázka jazyka KalashScript. Spuštění: F9 v editoru nebo RUN AHOJ

func pozdrav(jmeno) {
    return "Ahoj, " + jmeno + "!"
}

jmeno = trim(input("Jak se jmenuješ? "))
if jmeno == "" {
    jmeno = "neznámý"
}
color(0x0E)
print(pozdrav(jmeno))
color()
print("Dnes je", date(), "a jméno má", len(jmeno), "znaků.")

print("Malá násobilka 7:")
for i = 1 to 10 {
    print(pad(i, -3) + " x 7 =" + pad(i * 7, -4))
}
