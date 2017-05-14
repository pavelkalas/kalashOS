# Hádej číslo
cislo = rnd(100) + 1
pokusy = 0
print("Myslím si číslo od 1 do 100.")
while true {
    tip = int(input("Tvůj tip: "))
    if tip == null {
        print("To není číslo.")
        continue
    }
    pokusy += 1
    if tip < cislo { print("Víc!") }
    else if tip > cislo { print("Míň!") }
    else { break }
}
print("Správně! Počet pokusů:", pokusy)
