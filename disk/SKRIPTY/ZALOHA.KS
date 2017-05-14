# Záloha souborů: RUN ZALOHA zdroj cíl
# Zkopíruje jen soubory, které v cíli chybí nebo mají jinou velikost.
a = args()
if len(a) != 2 {
    print("Použití: ZALOHA zdroj cíl      např. ZALOHA \\DOPISY \\ZALOHA")
    exit()
}
if not isdir(a[1]) { mkdir(a[1]) }

kopii = 0
preskoceno = 0
for jm in files(a[0]) {
    z = a[0] + "\\" + jm
    c = a[1] + "\\" + jm
    if isdir(z) { continue }
    if exists(c) and size(c) == size(z) {
        preskoceno += 1
        continue
    }
    run("COPY " + z + " " + c + " /Y")
    kopii += 1
}
print("Zkopírováno:", kopii, " beze změny:", preskoceno)
