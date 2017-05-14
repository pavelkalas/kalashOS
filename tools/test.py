#!/usr/bin/env python3
"""Integracni test: nabootuje KalashOS v QEMU, pise na klavesnici, cte obrazovku
a nakonec overi disk nezavislymi nastroji (fsck.fat, mtools).
Bezi v 11 nezavislych castech soubezne, kazda ma vlastni VM a vlastni disk.
Pouziti: test.py boot.bin kernel.bin [adresar_pro_screenshoty]"""
import ast, hashlib, json, os, re, socket, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
SHIFTED = dict(zip('!@#$%^&*()_+{}:"~|<>?', '1234567890-=[];\'`\\,./'))
NAMES = {' ': 'spc', '-': 'minus', '=': 'equal', '[': 'bracket_left', ']': 'bracket_right', ';': 'semicolon',
         "'": 'apostrophe', '`': 'grave_accent', '\\': 'backslash', ',': 'comma', '.': 'dot', '/': 'slash',
         '\n': 'ret', '\t': 'tab'}


class VM:
    def __init__(self, img, tmp, vga='std'):
        self.tmp = tmp
        self.w, self.h = (150, 56) if vga == 'std' else (80, 25)
        sock = os.path.join(tmp, 'qmp')
        if os.path.exists(sock):
            os.unlink(sock)
        self.p = subprocess.Popen(['qemu-system-i386', '-m', '64', '-drive', f'file={img},format=raw,if=ide',
                                   '-rtc', 'base=2026-05-14T18:58:00', '-display', 'none', '-vga', vga, '-no-reboot',
                                   '-qmp', f'unix:{sock},server,nowait'])
        for _ in range(100):
            try:
                self.s = socket.socket(socket.AF_UNIX)
                self.s.connect(sock)
                break
            except OSError:
                time.sleep(.1)
        self.f = self.s.makefile('r')
        self.f.readline()
        self.qmp('qmp_capabilities')

    def qmp(self, cmd, **args):
        self.s.sendall(json.dumps({'execute': cmd, 'arguments': args}).encode() + b'\n')
        while True:
            r = json.loads(self.f.readline())
            if 'return' in r:
                return r['return']
            if 'error' in r:
                raise RuntimeError(r['error'])

    def key(self, combo):
        ks = combo.split('-')
        for down, seq in ((True, ks), (False, ks[::-1])):
            for k in seq:
                self.qmp('input-send-event', events=[{'type': 'key', 'data': {
                    'down': down, 'key': {'type': 'qcode', 'data': k}}}])
                time.sleep(.004)

    def keys(self, *combos):
        for c in combos:
            self.key(c)

    def type(self, text):
        for c in text:
            if c in SHIFTED:
                self.key('shift-' + NAMES.get(SHIFTED[c], SHIFTED[c]))
            elif c.isupper():
                self.key('shift-' + c.lower())
            else:
                self.key(NAMES.get(c, c))

    def raw(self):
        f = os.path.join(self.tmp, 'vram')
        self.qmp('pmemsave', val=SHOWN, size=self.w * self.h * 2, filename=f)
        return open(f, 'rb').read()

    def screen(self):
        d = self.raw()[::2].decode('cp852')
        return '\n'.join(d[i:i + self.w].rstrip() for i in range(0, len(d), self.w))

    def wait(self, text, timeout=15):
        end = time.time() + timeout
        while time.time() < end:
            s = self.screen()
            if text in s:
                return s
            time.sleep(.05)
        raise AssertionError(f'na obrazovce chybi {text!r}:\n{self.screen()}')

    def cmd(self, line, expect=None):
        """Spusti prikaz na ciste obrazovce a vrati jeho vystup."""
        self.type('cls\n')
        self.wait('PŘIPRAVEN')
        self.type(line + '\n')
        time.sleep(.15)
        return self.wait(expect) if expect else self.wait('PŘIPRAVEN')

    def shot(self, name):
        if SHOTS:
            self.qmp('screendump', filename=os.path.join(SHOTS, name + '.png'), format='png')

    def quit(self):
        self.qmp('quit')
        self.p.wait()


BOOT, KERNEL = map(os.path.abspath, sys.argv[1:3])
# adresa pole se znaky, ktere jsou prave videt (v grafickem rezimu text ve VRAM neni)
SHOWN = next(int(x.split()[0], 16) for x in subprocess.run(['nm', KERNEL.replace('.bin', '.elf')], check=True,
             capture_output=True, text=True).stdout.splitlines() if x.endswith(' shown'))
SHOTS = os.path.abspath(sys.argv[3]) if len(sys.argv) > 3 else None
passed = 0


def check(cond, what, info=''):
    global passed
    if not cond:
        raise AssertionError(f'{what}\n{info}')
    passed += 1
    print('  ok  ', what, flush=True)


def mt(*a):
    return subprocess.run(a, check=True, capture_output=True, env={**os.environ, 'MTOOLSRC': '/dev/null'}).stdout


def boot(img, tmp, shot=False, vga='std'):
    vm = VM(img, tmp, vga)
    vm.wait('Stiskněte', 30)
    if shot:
        vm.shot('1-start')
    vm.key('spc')
    vm.wait('Vítejte!')
    vm.wait('PŘIPRAVEN')
    return vm


def row(vm, y):
    return vm.screen().split('\n')[y]


def run_part(part):
    """Vrati None, nebo text chyby."""
    name = part.__name__
    with tempfile.TemporaryDirectory() as tmp:
        img = os.path.join(tmp, 'disk.img')
        subprocess.run(['sh', HERE + '/mkimg.sh', BOOT, KERNEL, img], check=True, stdout=subprocess.DEVNULL)
        vm = None
        try:
            if part is skripty:
                pridej_skripty(img, tmp)
            if part in (priklady, navod, navod_text):
                pridej_priklady(img, tmp)
            vm = boot(img, tmp, name == 'editor', 'cirrus' if part in TEXT else 'std')
            part(vm)
            vm.type('exit')
            try:
                vm.key('ret')
            except (OSError, ValueError):           # VM zmizi driv, nez se klavesa pusti
                pass
            check(vm.p.wait(timeout=10) == 0, name + ': EXIT vypne pocitac')
            r = subprocess.run(['fsck.fat', '-n', '-v', img], capture_output=True, text=True)
            check(r.returncode == 0, name + ': fsck.fat bez chyb', r.stdout + r.stderr)
            if part in AFTER:                       # druhy start se stejnym diskem
                vm = AFTER[part](img, tmp)
        except Exception as e:
            if vm and vm.p.poll() is None:
                print(vm.screen())
                vm.shot('chyba-' + name)
            return f'{name}: {type(e).__name__}: {e}'
        finally:
            if vm and vm.p.poll() is None:
                vm.p.kill()
                vm.p.wait()


def persistence(img, tmp):
    ls = mt('mdir', '-i', img, '-/', '-b', '::').decode('cp852', 'replace')
    check('::/DOPISY/AHOJ.TXT' in ls, 'mtools vidi soubor vytvoreny v KalashOS', ls)
    text = mt('mcopy', '-i', img, '::/DOPISY/AHOJ.TXT', '-').decode('cp852')
    check(text == 'Ahoj svete\r\nPříliš žluťoučký kůň\r\n', 'obsah souboru sedi vcetne diakritiky', repr(text))
    subprocess.run(['sh', HERE + '/mkimg.sh', BOOT, KERNEL, img], check=True, stdout=subprocess.DEVNULL)
    vm = boot(img, tmp)
    vm.key('f12')
    check('Ahoj svete' in vm.cmd('type dopisy\\ahoj.txt'), 'soubory preziji restart i novy build')
    return vm


def editor(vm):
    vm.shot('2-shell')
    # ceska klavesnice (vychozi): cislice s hackem, Z/Y, mrtve klavesy, AltGr
    vm.type('echo ')
    vm.keys('2', '3', '4', '5', '6', '7', '8', '9', '0', 'y', 'semicolon', 'equal', 'e', 'shift-equal', 'd',
            'alt_r-q', 'ret')
    vm.wait('\něščřžýáíézůéď\\\n')
    check(True, 'ceska klavesnice')
    vm.key('f12')

    # blikani: stejna bunka musi v case stridat dve podoby
    seen = {vm.raw()[2:4] for _ in range(60) if not time.sleep(.05)}
    check(len(seen) == 2, 'hlavicka blika', seen)
    foot = {vm.raw()[-28:] for _ in range(60) if not time.sleep(.05)}
    check(len(foot) == 2, 'paticka blika', foot)

    s = vm.cmd('dir')
    check('README   TXT' in s and 'AUTOEXEC BAT' in s and 'SKRIPTY' in s, 'DIR', s)
    vm.shot('3-dir')
    s = vm.cmd('help', 'HELP <příkaz>')
    check('XCOPY' in s and 'ATTRIB' in s, 'HELP', s)
    vm.shot('4-help')

    # adresare
    vm.cmd('md dopisy')
    check('existuje' in vm.cmd('md dopisy'), 'MD existujiciho hlasi chybu')
    check('C:\\DOPISY>' in vm.cmd('cd dopisy'), 'CD')
    check('nalezena' in vm.cmd('cd neni'), 'CD do neexistujiciho')

    # editor
    vm.type('edit ahoj.txt\n')
    vm.wait('VKLÁDÁNÍ')
    vm.type('Ahoj svete\n')
    vm.wait('NEULOŽENO')
    vm.key('f12')
    vm.keys('shift-p', '5', '9', 'l', 'i', '3', 'spc')
    vm.keys('6', 'l', 'u', 'shift-equal', 't', 'o', 'u', '4', 'k', '7', 'spc', 'k', 'semicolon', 'shift-equal', 'n',
            'ret')
    vm.key('f12')
    vm.wait('kůň')
    s = vm.screen()
    check('\nPříliš žluťoučký kůň\n' in s, 'psani cestiny v editoru', s)
    vm.shot('5-editor')
    vm.key('f2')
    vm.wait('ULOŽENO')
    vm.type('smazat')
    vm.key('esc')
    vm.wait('Neuložené')
    vm.shot('6-dialog')
    vm.type('n')
    vm.wait('PŘIPRAVEN')
    check('žluťoučký' in vm.cmd('type ahoj.txt'), 'ulozeno pres F2, neulozene zahozeno')
    # editor: oznaceni, kopirovani, vlozeni, hledani
    vm.type('edit blok.txt\n')
    vm.wait('VKLÁDÁNÍ')
    vm.type('jedna\n')
    vm.keys('ctrl-home', 'shift-down', 'ctrl-c', 'ctrl-end', 'ctrl-v', 'ctrl-v')
    vm.key('f3')
    vm.wait('Hledat')
    vm.type('dna\n')
    time.sleep(.2)
    check('Řádek 1/4  Sloupec 3' in vm.screen(), 'blok a hledani', vm.screen())
    vm.keys('ctrl-s', 'f10')
    vm.wait('PŘIPRAVEN')
    check(vm.cmd('type blok.txt').count('\njedna') == 3, 'kopirovani bloku')


def soubory(vm):
    vm.key('f12')
    vm.cmd('md dopisy')
    vm.cmd('cd dopisy')
    vm.cmd('echo x > ahoj.txt')
    vm.cmd('echo y > blok.txt')
    # presmerovani, copy, ren, del, wildcards
    vm.cmd('echo prvni > a.txt')
    vm.cmd('echo druhy >> a.txt')
    s = vm.cmd('type a.txt')
    check('\nprvni' in s and '\ndruhy' in s, 'presmerovani > a >>', s)
    vm.cmd('copy a.txt b.txt', 'zkopírováno')
    vm.cmd('copy *.txt ..', '4 soubor')
    vm.cmd('ren b.txt c.dat')
    s = vm.cmd('dir')
    check('C        DAT' in s and 'B        TXT' not in s, 'COPY + REN', s)
    vm.type('copy a.txt c.dat\n')
    vm.wait('Přepsat')
    vm.type('a')
    vm.wait('1 soubor')
    check('totožné' in vm.cmd('move a.txt a.txt'), 'MOVE na sebe sama nic nesmaze')
    check('prvni' in vm.cmd('type a.txt'), '... soubor zustal')
    vm.type('del a.txt\n')
    check('nenalezen' in vm.cmd('type a.txt'), 'DEL')
    vm.type('ren *.dat *.bak\n')
    check('C        BAK' in vm.cmd('dir'), 'REN s maskou')
    vm.type('attrib +r c.bak\n')
    check('odepřen' in vm.cmd('del c.bak'), 'ATTRIB +R chrani soubor')
    vm.type('attrib -r c.bak\n')
    check('Neplatný název' in vm.cmd('touch moc.dlouha'), 'nazev mimo 8.3 odmitnut')
    check('Neznámý příkaz' in vm.cmd('blabla'), 'neznamy prikaz')
    vm.type('copy con con1.txt\n')
    vm.wait('Ctrl+Z')
    vm.type('radek z konzole\n')
    vm.key('ctrl-z')
    check('radek z konzole' in vm.cmd('type con1.txt'), 'COPY CON')


def adresare(vm):
    vm.key('f12')
    vm.cmd('md dopisy')
    # strom, xcopy, rd
    vm.cmd('md x')
    vm.cmd('md x\\y')
    vm.cmd('echo hloubka > x\\y\\z.txt')
    check('Zkopírováno' in vm.cmd('xcopy x kopie'), 'XCOPY')
    s = vm.cmd('tree /f')
    check('└───Z.TXT' in s and 'KOPIE' in s, 'TREE', s)
    vm.shot('7-tree')
    check('není prázdný' in vm.cmd('rd x'), 'RD neprazdneho odmitnut')
    check('uvnitř' in vm.cmd('xcopy x x\\y'), 'XCOPY do sebe odmitnut')
    vm.type('move x\\y dopisy\n')
    time.sleep(.3)
    vm.type('cls\ndeltree x\n')
    vm.wait('A/N')
    vm.type('a')
    check('X            ' not in vm.cmd('dir'), 'DELTREE')
    check('nalezena' in vm.cmd('cd x'), 'smazany adresar neexistuje')

    # davka, adresar pres vic clusteru, strankovani
    vm.type('copy con t.bat\n')
    vm.wait('Ctrl+Z')
    vm.type('@echo off\necho Parametr %1!\nmd %1\ncd %1\n')
    vm.key('f6')
    s = vm.cmd('t slozka')
    check('Parametr slozka!' in s and 'C:\\SLOZKA>' in s, 'davka s parametrem', s)
    vm.type('cls\n')
    for i in range(70):
        vm.type(f'touch f{i}\n')
    check('70 soubor' in vm.cmd('dir'), 'adresar roste pres vic clusteru')
    vm.cmd('dir /p', 'Další stránka')
    vm.key('esc')
    vm.wait('PŘIPRAVEN')
    vm.type('del *.*\n')
    vm.wait('A/N')
    vm.type('a')
    check(' 0 soubor' in vm.cmd('dir'), 'DEL *.*')
    vm.cmd('cd ..')
    vm.cmd('rd slozka')
    check('nalezena' in vm.cmd('cd slozka'), 'RD')


def commander(vm):
    vm.key('f12')
    # doplnovani a historie
    vm.type('cls\ntype read\t')
    vm.wait('type README.TXT')
    vm.key('esc')
    vm.key('up')
    vm.wait('>cls')
    vm.key('esc')
    check(True, 'Tab a historie')
    s = vm.cmd('date')
    check('čtvrtek 14.05.2026' in s, 'DATE', s)
    check('11.11.2030' in vm.cmd('date 11.11.2030') and '18:0' in vm.cmd('time 18:05'), 'nastaveni data a casu')
    check('Neplatné' in vm.cmd('date 31.2.2030'), 'neplatne datum')
    s = vm.cmd('mem')
    check('65 5' in s, 'MEM', s)

    # Kalash Commander
    vm.key('f2')
    vm.wait('Kalash Commander, volno')
    vm.shot('8-commander')
    vm.type('r')
    time.sleep(.2)
    seen = {row(vm, vm.h - 2) for _ in range(30) if not time.sleep(.1)}
    check(seen == {' README.TXT'}, 'KC: dole stoji jen relativni cesta', seen)
    vm.key('f7')
    vm.wait('Nový adresář')
    vm.type('kcdir\n')
    vm.wait('KCDIR')
    vm.type('r')                                    # skok na README.TXT
    vm.key('f5')
    vm.wait('Kopírovat README')
    for _ in range(20):
        vm.key('backspace')
    vm.type('\\kcdir\n')
    vm.wait('Kalash Commander, volno')
    vm.type('k')                                    # skok na KCDIR
    vm.key('ret')
    vm.wait('C:\\KCDIR')
    s = vm.wait('NAHORU')
    check('README.TXT' in s, 'KC: adresar, kopie, vstup', s)
    vm.keys('down', 'f8')
    vm.wait('Smazat soubor README.TXT?')
    vm.shot('9-smazat')
    vm.type('a')
    vm.wait('Souborů: 0')
    check(True, 'KC: mazani')
    vm.key('f10')
    vm.wait('PŘIPRAVEN')
    check('KCDIR' in vm.cmd('dir'), 'navrat do terminalu')


def sprava(vm):
    vm.key('f12')
    vm.cmd('md audit')
    s = vm.cmd('log')
    check('start systému' in s and 'AUDIT  ADMIN        MD audit' in s, 'LOG', s)
    vm.shot('10-log')
    vm.type('about\n')
    vm.wait('SPRÁVA', 20)
    vm.shot('11-about')
    vm.key('esc')
    check('Nejdřív' in vm.cmd('lock'), 'LOCK bez uctu odmitnut')
    vm.type('user add pavel\n')
    for _ in range(2):
        vm.wait('Heslo ')
        vm.type('Tajne123\n')
        time.sleep(.3)
    vm.wait('Účet PAVEL vytvořen')
    vm.type('lock\n')
    vm.wait('Stanice je uzamčena')
    vm.type('Tajne123\n')
    vm.wait('PŘIPRAVEN')
    vm.key('f5')
    vm.wait('Poslední události')
    time.sleep(3)
    s = vm.screen()
    check('odemčena' in s and 'PAVEL' in s, 'SYSMON', s)
    load = int(s.split('Aktuálně')[1].split('%')[0])
    check(load < 50, f'zatizeni v klidu je nizke ({load} %)')
    vm.shot('12-sysmon')
    vm.key('esc')
    vm.wait('PŘIPRAVEN')


def prihlaseni(img, tmp):
    name, salt, digest = mt('mcopy', '-i', img, '::/SYSTEM/USERS.CFG', '-').decode().strip().split(':')
    d = hashlib.sha256((salt + 'Tajne123').encode()).digest()
    for _ in range(4096):
        d = hashlib.sha256(d + salt.encode()).digest()
    check(name == 'PAVEL' and d.hex() == digest.lower(), 'hash hesla sedi s SHA-256 z Pythonu', digest)
    # plny protokol se ma pri dalsim zapisu zkratit na novejsi polovinu
    log = mt('mcopy', '-i', img, '::/SYSTEM/EVENTS.LOG', '-').decode('cp852')
    line = re.compile(r'\d\d\.\d\d\.\d{4} \d\d:\d\d:\d\d  (INFO |WARN |AUDIT)  \S+ +\S.*')
    check(all(line.fullmatch(x) for x in log.split('\r\n')[:-1]), 'format protokolu', log)
    big = os.path.join(tmp, 'big')
    with open(big, 'w', newline='') as f:
        f.writelines(f'01.01.2026 00:00:00  INFO   TEST         zaznam {i:04}\r\n' for i in range(700))
    mt('mcopy', '-o', '-i', img, big, '::/SYSTEM/EVENTS.LOG')
    vm = VM(img, tmp)
    vm.wait('Stiskněte', 30)
    vm.key('spc')
    vm.wait('Přihlaste se')
    vm.key('f12')
    vm.type('pavel\nspatne\n')
    vm.wait('Neplatné jméno')
    check('C:\\>' not in vm.screen(), 'spatne heslo odmitnuto')
    vm.shot('13-login')
    time.sleep(1)
    vm.type('Tajne123\n')
    vm.wait('PŘIPRAVEN')
    vm.key('f12')
    s = vm.cmd('log')
    check('WARN' in s and 'neúspěšné přihlášení: pavel' in s, 'prihlaseni a zaznam pokusu', s)
    vm.quit()
    log = mt('mcopy', '-i', img, '::/SYSTEM/EVENTS.LOG', '-').decode('cp852')
    ok = 'zaznam 0699' in log and 'zaznam 0100' not in log and len(log) < 32768
    check(ok and all(line.fullmatch(x) for x in log.split('\r\n')[:-1]), 'plny protokol se zkratil', log[:300])
    r = subprocess.run(['fsck.fat', '-n', img], capture_output=True, text=True)
    check(r.returncode == 0, 'fsck.fat po zkraceni protokolu', r.stdout)


KS = {
    'JAZYK': r"""
func fakt(n) { if n < 2 { return 1 }
    return n * fakt(n - 1) }
func lokalni() { let x = 99
    return x }
x = 1
print("A", 2 + 3 * 4 - 10 / 3, (2 + 3) * 4, -7 % 3, 0x1F, fakt(10), lokalni(), x)
s = ""
for i = 10 to 1 step -3 { s += i + "," }
for c in "abc" { if c == "b" { continue }
    s += c }
i = 0
while true { i += 1
    if i > 5 { break } }
print("B", s, i, 1 < 2 and not (3 == 4) or false, "a" < "b", "5" == 5)
p = [3, 1, 2]
push(p, 10)
p[0] = p[-1] * 2
q = [[1, 2], [3, 4]]
q[1][0] += 5
print("C", p, sort(p), q, len(p), pop(p, 0), find(p, 2), [1] + [2])
print("D", upper("příliš"), sub("abcdef", 2, 3), sub("abcdef", -2), replace("a-b-c", "-", "+"), join(split("x y z", " "), "/"))
print("E", int("42") + 1, int("x"), pad(7, -3) + "|" + pad("k", 3) + "|", repeat("=-", 3), asc("A"), chr(66), 'C:\x', "t\\n")
print("F", min(3, 1, 2), max(3, 1, 2), abs(-5), (0 - 2147483647 - 1) / -1, 2147483647 + 1, args())
write("t1.txt", "jedna\ndva")
append("t1.txt", "\ntri")
print("G", len(split(read("t1.txt"), "\n")), exists("t1.txt"), size("t1.txt"), files("T1.*"))
remove("t1.txt")
print("H", exists("t1.txt"), find(output("ver"), "Enterprise") > 0)
velke = array(1000, 1)
n = 0
for k = 1 to 30000 { n += velke[k % 1000] }
t = ""
for k = 1 to 3000 { t = t + "x" }
print("I", n, len(t), rnd(10) < 10)
""",
    'CHYBA': 'x = 1\n\nprint(x + y)\n',
    'SYNTAX': 'if 1 {\n  print("a"\n}\n',
    'NULA': 'print(5 / 0)\n',
    'REKURZE': 'func f(n) { return f(n + 1) }\nf(0)\n',
    'PAMET': 'a = []\nwhile true { push(a, repeat("x", 100000)) }\n',
    'SMYCKA': 'print("bezi")\nwhile true { }\n',
    'VNOR': 'print("venku")\nrun("run nula")\nprint("zpet")\n',
    'KONEC': 'print("pred")\nexit()\nprint("po")\n',
}


def pridej_skripty(img, tmp):
    f = os.path.join(tmp, 'ks')
    for name, text in KS.items():
        with open(f, 'wb') as o:
            o.write(text.replace('\n', '\r\n').encode('cp852'))
        mt('mcopy', '-i', img, f, f'::/{name}.KS')


def skripty(vm):
    vm.key('f12')
    s = vm.cmd('jazyk a1 b2')
    vm.shot('14-skript')
    for line in ('A 11 20 -1 31 3628800 99 1', 'B 10,7,4,1,ac 6 1 1 0', 'C [1, 2, 10] [1, 2, 10, 20] [[1, 2], [8, 4]] 4 20 1 [1, 2]',
                 'D PŘÍLIŠ cde ef a+b+c x/y/z', 'E 43 null   7|k  | =-=-=- 65 B C:\\x t\\n', 'F 1 3 5 -2147483648 -2147483648 [a1, b2]',
                 'G 3 1 15 [T1.TXT]', 'H 0 1', 'I 30000 3000 1'):
        check('\n' + line + '\n' in vm.wait('\nI 3', 30), 'jazyk: ' + line[:30], vm.screen())
    check('CHYBA.KS, řádek 3: Neznámá proměnná y' in vm.cmd('run chyba'), 'chyba hlasi radek')
    check('SYNTAX.KS, řádek' in vm.cmd('syntax'), 'syntakticka chyba')
    check('Dělení nulou' in vm.cmd('nula'), 'deleni nulou neshodi system')
    vm.cmd('rekurze', 'Příliš hluboká rekurze')
    vm.cmd('pamet', 'Došla paměť')
    check('\nvenku\nNULA.KS, řádek 1' in vm.cmd('vnor') and '\nzpet' in vm.screen(), 'chyba ve vnorenem skriptu nezastavi vnejsi')
    check('\npo' not in vm.cmd('konec', 'pred'), 'exit()')
    check('\npred' in vm.cmd('konec > o.txt') or 'pred' in vm.cmd('type o.txt'), 'presmerovani vystupu skriptu')
    vm.cmd('smycka', 'bezi')
    vm.key('ctrl-c')
    vm.wait('Přerušeno')
    vm.wait('PŘIPRAVEN')
    check(True, 'Ctrl+C zastavi nekonecnou smycku')
    # editor: F9 a skok na chybu
    vm.type('edit chyba.ks\n')
    vm.wait('VKLÁDÁNÍ')
    vm.shot('15-editor-skript')
    vm.key('f9')
    vm.wait('Hotovo, stiskněte')
    vm.key('spc')
    vm.wait('Řádek 3/')
    vm.key('esc')
    vm.wait('PŘIPRAVEN')
    check(True, 'editor: F9 a skok na radek s chybou')
    # ukazky
    vm.type('cls\ncd skripty\nhad\n')
    vm.wait('Body: 0')
    time.sleep(.5)
    vm.shot('16-had')
    vm.wait('Konec hry', 30)
    vm.key('ret')
    vm.wait('PŘIPRAVEN')
    check(True, 'HAD')
    vm.type('ahoj\n')
    vm.wait('Jak se')
    vm.type('Pavel\n')
    check('Ahoj, Pavel!' in vm.wait('10 x 7 =  70'), 'AHOJ')
    vm.cmd('cd ..')
    check('Zkopírováno: 4  beze změny: 0' in vm.cmd('run skripty\\zaloha \\skripty \\zal', 'beze změny'), 'ZALOHA', vm.screen())
    vm.cmd('cd skripty')
    for path, rel in (('had.ks', 'HAD.KS'), ('..\\readme.txt', '..\\README.TXT'), ('..\\zal\\had.ks', '..\\ZAL\\HAD.KS')):
        vm.type(f'edit {path}\n')
        vm.wait('VKLÁDÁNÍ')
        check(row(vm, vm.h - 2).startswith(f' {rel}  '), 'relativni cesta ' + rel, row(vm, vm.h - 2))
        vm.key('esc')
        vm.wait('PŘIPRAVEN')
    vm.cmd('cd ..')
    check('Zkopírováno: 0  beze změny: 4' in vm.cmd('run skripty\\zaloha \\skripty \\zal', 'beze změny'), 'ZALOHA podruhe')


def textovy_rezim(vm):
    """Karta bez Bochs VBE: system musi zustat v 80x25 a normalne fungovat."""
    commander(vm)


def grafika(vm):
    f = os.path.join(vm.tmp, 's.ppm')
    vm.qmp('screendump', filename=f)
    d = open(f, 'rb').read()
    check(d[:15].split()[1:3] == [b'1200', b'900'], 'rozliseni 1200x900', d[:15])
    vm.key('f12')
    # dlouha cesta v hlavicce roluje, kratka stoji
    vm.type('cls\n')
    for _ in range(12):
        vm.type('md adresar8\ncd adresar8\n')
    vm.wait('PŘIPRAVEN')
    time.sleep(1)
    check(vm.screen().count('ADRESAR8') >= 11, 'hluboka cesta')
    vm.key('f2')
    vm.wait('Kalash Commander')
    seen = {row(vm, 1)[:75] for _ in range(50) if not time.sleep(.1)}
    check(len(seen) > 5, 'KC: dlouha cesta v panelu roluje', seen)
    vm.shot('17-dlouha-cesta')
    vm.key('esc')
    vm.wait('PŘIPRAVEN')


def docs():
    """Hesla navodu z kernel/ksdoc.c jako n-tice retezcu."""
    t = open(HERE + '/../kernel/ksdoc.c', encoding='utf-8').read()
    return ast.literal_eval('[' + t.split('/* DOCS */')[1].split('/* KONEC */')[0].replace('{ "', '("').replace('" },', '"),') + ']')


def pridej_priklady(img, tmp):
    f = os.path.join(tmp, 'ks')

    def put(name, text):
        with open(f, 'wb') as o:
            o.write(text.replace('\n', '\r\n').encode('cp852'))
        mt('mcopy', '-i', img, f, f'::/{name}.KS')
    for i, d in enumerate(docs()):
        put(f'D{i}', d[5] + f'append("OK.TXT", "{i} ")\n')
    put('VSE', f'for i = 0 to {len(docs()) - 1} {{ run("RUN D" + i) }}\ncls()\nprint("VSECHNO HOTOVO")\n')
    put('X', 'x = 1\nprint(sub("abc", 1))\n')


def priklady(vm):
    src = open(HERE + '/../kernel/script.c', encoding='utf-8').read()
    names = set(re.findall(r'\{ "(\w+)", \d+, \w+, f_', src))
    check(len(names) > 50 and names <= {d[1] for d in docs()}, 'navod popisuje vsechny funkce', names - {d[1] for d in docs()})
    vm.key('f12')
    vm.type('vse\n')
    for _ in range(300):                            # Enter obslouzi okna, input() a key()
        if 'VSECHNO HOTOVO' in vm.screen():
            break
        vm.key('ret')
        time.sleep(.15)
    vm.wait('VSECHNO HOTOVO')
    time.sleep(.3)
    vm.cmd('type ok.txt')
    done = set(vm.raw()[::2].decode('cp852').split())       # radky se zalamuji i uvnitr cisel
    bad = [d[1] for i, d in enumerate(docs()) if str(i) not in done and d[1] != 'exit']
    check(not bad, f'vsech {len(docs())} prikladu z navodu funguje', bad)


def navod(vm):
    """F6 v editoru otevrenem z Commanderu."""
    half = vm.w // 2
    right = lambda: '\n'.join(l[half:] for l in vm.screen().split('\n'))
    left = lambda: '\n'.join(l[:half].rstrip() for l in vm.screen().split('\n'))
    vm.key('f12')
    vm.key('f2')
    vm.wait('Kalash Commander')
    vm.type('x')
    vm.key('f4')
    vm.wait('VKLÁDÁNÍ')
    vm.keys('down', *['right'] * 7, 'f6')            # kurzor na "sub"
    vm.wait('návod')
    s = right()
    check('sub(text, od, delka)' in s and 'záporné od' in s and 'print(sub(s, 0, 6)' in s, 'F6 otevre navod u slova pod kurzorem', s)
    check('\nx = 1\nprint(sub("abc", 1))' in left(), 'editor zustal vlevo', left())
    vm.shot('18-navod' if vm.w > 80 else '19-navod-text')
    seen = {row(vm, 0)[29:-26] for _ in range(40) if not time.sleep(.1)}
    check(len(seen) > 5 and any('C:\\X.KS' in x for x in seen), 'nahore klouze cela cesta', seen)
    check(row(vm, vm.h - 2).startswith(' X.KS  '), 'dole relativni cesta', row(vm, vm.h - 2))
    vm.key('home')
    vm.wait('jmeno = hodnota')
    vm.key('right')
    vm.wait('print(a, b, ...)')
    vm.key('end')
    vm.wait('XCOPY adresář cíl')
    check('run("XCOPY")' in right(), 'prikazy terminalu v navodu', right())
    vm.key('home')
    for _ in range(3):
        vm.key('down')
    vm.wait('if podmínka')
    vm.key('ret')
    time.sleep(.3)
    s = left()
    check('print(sub("abc", 1))\nvek = 18\nif vek < 15 {\n    print("dítě")' in s, 'Enter vlozi priklad pod radek', s)
    vm.type('# psani')
    vm.wait('# psani')
    vm.key('f9')
    s = vm.wait('Hotovo, stiskněte')
    check('\nbc\ndospělý\n' in s, 'vlozeny priklad jde rovnou spustit', s)
    vm.key('spc')
    vm.wait('návod')
    vm.keys('f6', 'f6')
    time.sleep(.3)
    check('návod' not in vm.screen(), 'F6 navod zavre', vm.screen())
    vm.key('esc')
    vm.wait('Kalash Commander')
    vm.key('esc')
    vm.wait('PŘIPRAVEN')


def navod_text(vm):
    navod(vm)


PARTS = [editor, soubory, adresare, commander, sprava, skripty, textovy_rezim, grafika, priklady, navod, navod_text]
TEXT = [textovy_rezim, navod_text]
AFTER = {editor: persistence, sprava: prihlaseni}
start = time.time()
with ThreadPoolExecutor(max(1, min(len(PARTS), (os.cpu_count() or 2) - 2))) as ex:
    errors = [e for e in ex.map(run_part, PARTS) if e]
for e in errors:
    print('SELHALO', e)
print(f'{passed} kontrol v poradku, {len(errors)} casti selhalo ({time.time() - start:.0f} s)')
sys.exit(bool(errors))
