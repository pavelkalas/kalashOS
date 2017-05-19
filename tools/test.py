#!/usr/bin/env python3
"""Integracni test: nabootuje KalashOS v QEMU, pise na klavesnici, cte obrazovku
a nakonec overi disk nezavislymi nastroji (fsck.fat, mtools).
Bezi v nezavislych castech soubezne, kazda ma vlastni VM a vlastni disk.
Pouziti: test.py boot.bin kernel.bin [adresar_pro_screenshoty [cast,cast,...]]"""
import ast, atexit, hashlib, http.client, http.server, json, os, re, shutil, socket, ssl, subprocess, sys, tempfile, threading, time, traceback
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
SHIFTED = dict(zip('!@#$%^&*()_+{}:"~|<>?', '1234567890-=[];\'`\\,./'))
NAMES = {' ': 'spc', '-': 'minus', '=': 'equal', '[': 'bracket_left', ']': 'bracket_right', ';': 'semicolon',
         "'": 'apostrophe', '`': 'grave_accent', '\\': 'backslash', ',': 'comma', '.': 'dot', '/': 'slash',
         '\n': 'ret', '\t': 'tab'}


class VM:
    def __init__(self, img, tmp, vga='std', rtc='2026-05-14T18:58:00', size=(128, 48), net='user,id=n0', extra=(), disk=None, uefi=False, card='e1000', obal=()):
        self.tmp = tmp
        self.gap = .012 if uefi else .004               # klavesnice USB hlasi stav nejvys jednou za 8 ms
        self.w, self.h = size if vga == 'std' else (80, 25)
        sock = os.path.join(tmp, 'qmp')
        if os.path.exists(sock):
            os.unlink(sock)
        if uefi:                                        # firmware OVMF, 256 MB pameti; klavesnici pridava volajici
            v = os.path.join(tmp, 'vars.fd')
            if not os.path.exists(v):
                shutil.copy(OVMF + '/OVMF_VARS_4M.fd', v)
            extra = ('-machine', 'q35', '-m', '256', '-drive', f'if=pflash,format=raw,readonly=on,file={OVMF}/OVMF_CODE_4M.fd',
                     '-drive', f'if=pflash,format=raw,file={v}', *extra)
        # zapisy staci v pameti hostitele, ten pri testech nepada; bez cekani na jeho disk je sada mnohem rychlejsi
        disk, extra = ([x + ',cache=unsafe' if x.startswith('file=') and 'cache=' not in x else x for x in a] for a in (disk or ('-drive', f'file={img},format=raw,if=ide'), extra))
        self.p = subprocess.Popen([*obal, 'qemu-system-x86_64' if uefi else 'qemu-system-i386', '-m', '64', *disk,
                                   '-rtc', 'base=' + rtc, '-cpu', 'max', '-netdev', net, '-device', card + ',netdev=n0', '-display', 'none',
                                   '-vga', vga, '-no-reboot', *extra,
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
                try:
                    self.hold(k, down)
                except (OSError, ValueError, RuntimeError):  # stisk pocitac vypnul, odpoved uz neprijde
                    if self.p.wait(timeout=5):
                        raise
                    return
                time.sleep(self.gap)

    def hold(self, k, down):                            # drzet/pustit; QEMU stisk samo neopakuje
        self.qmp('input-send-event', events=[{'type': 'key', 'data': {'down': down, 'key': {'type': 'qcode', 'data': k}}}])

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

    def mys(self, x, y, *deje):
        """Ukazatel na znak x, y (absolutne, jako v okne QEMU); deje: klik, dvoj, dolu, nahoru, kolo+, kolo-"""
        self.qmp('input-send-event', events=[{'type': 'abs', 'data': {'axis': a, 'value': int((v + .5) * 32767 / m)}} for a, v, m in (('x', x, self.w), ('y', y, self.h))])
        time.sleep(.03)
        for d in deje:
            if d == 'dvoj':                             # aby se nepocital s predchozim kliknutim
                time.sleep(.5)
            b = {'kolo+': 'wheel-down', 'kolo-': 'wheel-up'}.get(d, 'left')
            for stav in {'klik': [1, 0], 'dvoj': [1, 0, 1, 0], 'dolu': [1], 'nahoru': [0]}.get(d, [1, 0]):
                self.qmp('input-send-event', events=[{'type': 'btn', 'data': {'button': b, 'down': bool(stav)}}])
                time.sleep(.03)
        time.sleep(.12)

    def najdi(self, text):
        """Souradnice textu na obrazovce."""
        return next((l.index(text), y) for y, l in enumerate(self.wait(text, 10).split('\n')) if text in l)

    def raw(self):
        f = os.path.join(self.tmp, 'vram')
        self.qmp('pmemsave', val=SHOWN, size=self.w * self.h * 2, filename=f)
        return open(f, 'rb').read()

    def screen(self):
        d = self.raw()[::2].decode('cp852')
        return '\n'.join(d[i:i + self.w].rstrip() for i in range(0, len(d), self.w))

    def wait(self, text, timeout=40):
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
OVMF = '/usr/share/OVMF'
passed = 0


def check(cond, what, info=''):
    global passed
    if not cond:
        raise AssertionError(f'{what}\n{info}')
    passed += 1
    print('  ok  ', what, flush=True)


def mt(*a):
    return subprocess.run(a, check=True, capture_output=True, env={**os.environ, 'MTOOLSRC': '/dev/null'}).stdout


def boot(img, tmp, shot=False, vga='std', rtc='2026-05-14T18:58:00', **kw):
    vm = VM(img, tmp, vga, rtc, **kw)
    if shot:
        time.sleep(2.2)
        vm.shot('1-start')
    vm.wait('Vítejte!', 60)
    vm.wait('PŘIPRAVEN')
    return vm


def row(vm, y):
    return vm.screen().split('\n')[y]


def okna(vm):
    """Vnitrky oken editoru: (text, panel vpravo, terminal dole); co neni otevrene, je ''."""
    l = [x.ljust(vm.w) for x in vm.screen().split('\n')]
    dna = [i for i, x in enumerate(l) if x[0] == '╚']
    x = l[dna[0]].index('╝')
    cast = lambda a, b, c, d: '\n' + '\n'.join(q[c:d].rstrip() for q in l[a:b]) + '\n'
    return (cast(3, dna[0], 1, x), cast(3, dna[0], x + 2, vm.w - 1) if x < vm.w - 1 else '',
            cast(dna[0] + 2, dna[1], 1, vm.w - 1) if len(dna) > 1 else '')


def cekej(f, co, timeout=20):
    end = time.time() + timeout
    while time.time() < end:
        r = f()
        if r:
            return r
        time.sleep(.05)
    raise AssertionError(co)


def run_part(part):
    """Vrati None, nebo text chyby."""
    name = part.__name__
    t0 = time.time()
    with tempfile.TemporaryDirectory() as tmp:
        img = os.path.join(tmp, 'disk.img')
        subprocess.run(['sh', HERE + '/mkimg.sh', BOOT, KERNEL, img], check=True, stdout=subprocess.DEVNULL)
        vm = None
        try:
            if part in (skripty, jazyk2):
                pridej_skripty(img, tmp)
            if part in (priklady, priklady2, navod, navod_text, terminal, terminal_text):
                pridej_priklady(img, tmp)
            if part is server:
                pridej_web(img, tmp)
            vm = boot(img, tmp, name == 'editor', 'cirrus' if part in TEXT else 'std',
                      'localtime' if part in (internet, sit) else '2026-05-14T18:58:00', **(presmerovani(name) if part in (server, pomucky, nahravani) else {}))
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
            print(f'  --   {name} {time.time() - t0:.0f} s', flush=True)
        except Exception as e:
            if vm and vm.p.poll() is None:
                print(vm.screen())
                vm.shot('chyba-' + name)
            radky = [x.lineno for x in traceback.extract_tb(e.__traceback__) if x.name not in ('wait', 'check')]
            kod = f' (QEMU skoncilo, kod {vm.p.poll()})' if vm and vm.p.poll() is not None else ''
            return f'{name} (radky {radky}): {type(e).__name__}: {e}{kod}'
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
    s = okna(vm)[0]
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
        if i % 10 == 9:                              # nepredbehnout pocitac
            vm.wait(f'touch f{i}\n')
    check('70 soubor' in vm.cmd('dir', '70 soubor'), 'adresar roste pres vic clusteru')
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
    check('65 0' in s, 'MEM', s)

    # Kalash Commander
    vm.key('f2')
    vm.wait('  volno ')
    vm.shot('8-commander')
    vm.type('r')
    time.sleep(.2)
    seen = {row(vm, vm.h - 2).split('  ')[0] for _ in range(30) if not time.sleep(.1)}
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
    vm.wait('  volno ')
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
    vm.wait('Nové heslo pro PAVEL')
    vm.type('Tajne123\n')
    vm.wait('Heslo znovu')
    vm.type('Tajne123\n')
    vm.wait('Účet vytvořen')
    vm.type('user add druhy\n')
    vm.wait('současné heslo (PAVEL)')
    vm.type('nevim\n')
    vm.wait('Nesprávné heslo')
    check('DRUHY' not in vm.cmd('user'), 'dalsi ucet jen po zadani vlastniho hesla')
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
    name, salt, digest, role = mt('mcopy', '-i', img, '::/SYSTEM/USERS.CFG', '-').decode().strip().split(':')
    check(role == 'S', 'prvni ucet je spravce')
    zapis(img, tmp, '/SYSTEM/USERS.CFG', f'{name}:{salt}:{digest}\n')      # tak to ukladaly verze do 4.2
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
    vm.wait('Přihlaste se', 60)
    vm.key('f12')
    vm.type('pavel\nspatne\n')
    vm.wait('Neplatné jméno')
    check('C:\\>' not in vm.screen(), 'spatne heslo odmitnuto')
    vm.shot('13-login')
    time.sleep(1)
    vm.type('Tajne123\n')
    vm.wait('PŘIPRAVEN')
    vm.key('f12')
    check(re.search('PAVEL +správce', vm.cmd('user')), 'ucet ze starsi verze je spravce', vm.screen())
    s = vm.cmd('log')
    check('WARN' in s and 'neúspěšné přihlášení: pavel' in s, 'prihlaseni a zaznam pokusu', s)
    vm.quit()
    log = mt('mcopy', '-i', img, '::/SYSTEM/EVENTS.LOG', '-').decode('cp852')
    ok = 'zaznam 0699' in log and 'zaznam 0100' not in log and len(log) < 32768
    check(ok and all(line.fullmatch(x) for x in log.split('\r\n')[:-1]), 'plny protokol se zkratil', log[:300])
    r = subprocess.run(['fsck.fat', '-n', img], capture_output=True, text=True)
    check(r.returncode == 0, 'fsck.fat po zkraceni protokolu', r.stdout)
    return blokace(img, tmp)


def zapis(img, tmp, name, text):
    f = os.path.join(tmp, 'zapis')
    with open(f, 'wb') as o:
        o.write(text if isinstance(text, bytes) else text.replace('\n', '\r\n').encode('cp852'))
    mt('mcopy', '-o', '-i', img, f, '::' + name)


def blokace(img, tmp):
    zapis(img, tmp, '/SYSTEM/SETTINGS.CFG', 'pokusy=3\nblokace=40\n')
    vm = VM(img, tmp)
    vm.wait('Přihlaste se', 60)
    vm.key('f12')
    vm.type('pavel\nx1\n')
    for i in (2, 3):
        vm.wait(f'zbývá pokusů: {4 - i}')
        time.sleep(1.1)
        vm.type(f'x{i}\n')
    vm.wait('Příliš mnoho pokusů')
    vm.shot('13-blokace')
    vm.type('Tajne123\n')
    time.sleep(1)
    check('PŘIPRAVEN' not in vm.screen(), 'pri blokaci neprojde ani spravne heslo')
    vm.quit()
    vm = VM(img, tmp)                               # restart a F8 blokaci nezrusi ani nezkrati
    time.sleep(1)
    end = time.time() + 60
    while 'Příliš mnoho pokusů' not in vm.screen() and time.time() < end:
        vm.key('f8')
        time.sleep(.2)
    s = vm.wait('Příliš mnoho pokusů')
    left = int(re.search(r'za 0:(\d\d)', s)[1])
    check(30 < left <= 40, f'blokace trva i po restartu s F8 (zbyva {left} s)', s)
    end = time.time() + 60                          # klavesnice zustala CZ, heslo vzniklo na US
    while 'Příliš' in vm.screen() and time.time() < end:
        time.sleep(.5)
    vm.type('pavel\nTajne123\n')
    vm.wait('PŘIPRAVEN')
    s = vm.wait('3× špatné heslo')                   # hlaska se vypise az po stavu
    check('Nouzový start' in s, 'po blokaci se jde prihlasit a system na pokusy upozorni', s)
    s = vm.cmd('log')
    check('přihlášení zablokováno na 40 s' in s, 'blokace je v protokolu', s)
    return vm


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
print("H", exists("t1.txt"), find(output("ver"), "KalashOS") > 0)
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
    'CHYTAC': 'n = 0\nwhile true { try { n += 1\nprint("pokus", n)\nsleep(100)\nerror("x") } catch e { if e != "x" { print("zachyceno") } } }\n',
    'SEZNAM': 'print("vybrano", menu("Vyber", ["nula", "jedna", "dva"]))\n',
    'DRZENI': r"""
print("ceka na drzeni")
while not keydown("w") or not keydown("UP") { }
print("drzi obe")
while keydown("UP") { }
print("pusteno", keydown("w"), keydown("d"), keydown("SHIFT"))
""",
    'NOVINKY': r"""
m = {a: 1, "dva slova": [1, 2], 3: {x: null}}
m.a += 4
m.novy += 1
m["dva slova"][0] = 9
print("A", m, m.nic, len(m), m["3"], type(m))
for k in m { if k == "a" { del(m, k) } }
print("B", keys(m), has(m, "a"), has([1, 2], 2), has("abc", "bc"), del(m, "nic"))
func vnitrni(x) { try { if x { return "z try" }
    print(1 / x) } catch e { return e } }
print("C", vnitrni(1), vnitrni(0))
func hluboko(n) { if n == 0 { error("dno") }
    hluboko(n - 1) }
x = 5
try { hluboko(50) } catch e { x = e }
try { try { error("1") } catch e { error(e + "2") } } catch e { x += e }
i = 0
for k = 1 to 5 { try { if k == 2 { continue }
    if k == 4 { break }
    i += k } catch { } }
print("D", x, i, true ? "ano" : "ne", 0 ? 1 : 0 ? 2 : 3)
try { nekonecna() } catch e { print("E", e) }
func nekonecna() { return nekonecna() }
func mensi(a, b) { return a.v < b.v }
print("F", sort([{v: 3}, {v: 1}, {v: 2}], "mensi"), call("max", 1, 7), map([1, 4], "sqrt"), reduce([1, 2, 3], "max", 0))
print("G", range(1, 3), range(3, 1, -1), slice([1, 2, 3], -2), slice([1, 2, 3], 1, 1), sum([1, 2]), reverse("abc"), reverse([1, 2]), sum(shuffle(range(1, 9))))
p = [1, 3]
insert(p, 1, 2)
insert(p, 3, 4)
q = clone(p)
q[0] = 0
print("H", p, q, pow(3, 5), sqrt(2147483647), hex(255), bin(5), band(6, 3), bor(6, 3), bxor(6, 3), shl(1, 31), shr(0 - 1, 28))
print("I", starts("abc", "ab"), ends("abc", "bc"), count("aXbX", "X"), format("{}-{4}{-4}|", 1, "a", "b"), center("x", 3) + "|", int("0xff"))
j = json_parse('{"a": [1, -2, 1.5, 99999999999], "b": {"c": "\u010dau\n\"x\""}, "d": [true, false, null], "e": {}, "f": []}')
print("J", j.a, asc(j.b.c), json_text(j.d), json_text({x: "a\"b\\c\n"}), json_text(json_parse(json_text(j))) == json_text(j))
for s in ["[1,]", "{a:1}", '"x', "[1 2]", "", "[1]x"] { try { json_parse(s)
    print("SPATNE", s) } catch e { out("+") } }
print()
write("t.txt", "a\nb\n")
copy("t.txt", "u.txt")
rename("u.txt", "w.txt")
mkdir("dd")
rmdir("dd")
print("K", lines("w.txt"), exists("u.txt"), exists("dd"), now().rok, now().tyden, urlenc("a č&"))
print("KONEC")
""",
}
NOVINKY_VYSTUP = (
    'A {a: 5, dva slova: [9, 2], 3: {x: null}, novy: 1} null 4 {x: null} mapa', 'B [dva slova, 3, novy] 0 1 1 0',
    'C z try Dělení nulou', 'D dno12 4 ano 3', 'E Příliš hluboká rekurze',
    'F [{v: 1}, {v: 2}, {v: 3}] 7 [1, 2] 3', 'G [1, 2, 3] [3, 2, 1] [2, 3] [2] 3 cba [2, 1] 45',
    'H [1, 2, 3, 4] [0, 2, 3, 4] 243 46340 FF 101 2 7 5 -2147483648 15', 'I 1 1 2 1-a      b|  x | 255',
    'J [1, -2, 1.5, 99999999999] 159 [1,0,null] {"x":"a\\"b\\\\c\\n"} 1', '++++++', 'K [a, b] 0 0 2026 4 a%20%C4%8D%26')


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
    vm.key('shift-f9')
    vm.wait('Hotovo, stiskněte')
    vm.key('spc')
    vm.wait('Řádek 3/')
    vm.key('esc')
    vm.wait('PŘIPRAVEN')
    check(True, 'editor: Shift+F9 pres celou obrazovku a skok na radek s chybou')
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
    check('Zkopírováno: 9  beze změny: 0' in vm.cmd('run skripty\\zaloha \\skripty \\zal', 'beze změny'), 'ZALOHA', vm.screen())
    vm.cmd('cd skripty')
    vm.cmd('cd ..')
    check('Zkopírováno: 0  beze změny: 9' in vm.cmd('run skripty\\zaloha \\skripty \\zal', 'beze změny'), 'ZALOHA podruhe')


def jazyk2(vm):
    vm.key('f12')
    vm.type('cls\nnovinky\n')
    for line in NOVINKY_VYSTUP:
        check('\n' + line + '\n' in vm.wait('\nKONEC', 20), 'jazyk: ' + line[:40], vm.screen())
    vm.shot('20-novinky')
    vm.type('drzeni\n')
    vm.wait('\nceka na drzeni')
    vm.hold('w', True)
    vm.hold('up', True)
    vm.wait('\ndrzi obe')
    time.sleep(.5)
    check('\npusteno' not in vm.screen(), 'keydown drzi, i kdyz se stisk neopakuje', vm.screen())
    vm.hold('up', False)
    check('pusteno 1 0 0' in vm.wait('\npusteno'), 'keydown po pusteni', vm.screen())
    vm.hold('w', False)
    vm.wait('PŘIPRAVEN')
    vm.key('ctrl-c')
    vm.cmd('cls')
    vm.cmd('chytac', 'pokus 3')
    vm.key('ctrl-c')
    check('zachyceno' not in vm.wait('Přerušeno'), 'Ctrl+C nejde zachytit pres try')
    vm.wait('PŘIPRAVEN')
    vm.cmd('seznam', 'dva')
    vm.shot('21-menu')
    vm.keys('down', 'down', 'ret')
    vm.wait('vybrano 2')
    check(True, 'menu()')


def ukazky(vm):
    vm.key('f12')
    vm.cmd('cd skripty')
    vm.type('cls\nukoly\n')
    vm.wait('+ přidat')
    vm.key('ret')
    vm.wait('Nový úkol:')
    vm.type('koupit chleba\n')
    vm.wait('[ ] koupit chleba')
    vm.keys('down', 'ret')
    vm.wait('Označit')
    vm.key('ret')
    vm.wait('[x] koupit chleba')
    vm.key('esc')
    vm.wait('Úkolů: 1')
    check('"hotovo":1' in vm.cmd('type ukoly.jsn'), 'UKOLY ulozene v JSON', vm.screen())
    vm.type('hodiny\n')
    vm.wait('čtvrtek 14. 5. 2026')
    vm.shot('22-hodiny')
    vm.key('spc')
    vm.wait('PŘIPRAVEN')
    vm.type('piskvor\n')
    vm.wait('PIŠKVORKY')
    vm.key('ret')                                   # stred, dalsi tahy po rade na prvni volne misto
    for k in ('up', 'left', 'down', 'down', 'right', 'right', 'up', 'up', 'left', 'left', 'down', 'down', 'right'):
        if 'Konec hry' in vm.screen():
            break
        vm.keys(k, 'ret')
        time.sleep(.3)
        if k == 'up':
            vm.shot('23-piskvorky')
    vm.wait('Hrát znovu?')
    vm.type('n')
    s = vm.wait('Skóre: {ty: ')
    check('pocitac: ' in s, 'PISKVOR', s)
    vm.type('bludiste\n')
    vm.wait('Poklady zbývá 3')
    a = vm.screen()
    vm.hold('right', True)
    time.sleep(.7)
    b = vm.screen()
    vm.hold('right', False)
    vm.shot('24-bludiste')
    check(a != b, 'BLUDISTE se otaci', b)
    vm.key('spc')
    s = vm.wait('Náboje 5', 10)
    vm.key('esc')
    s = vm.wait('Konec hry.')
    check('Úroveň 1, body: ' in s, 'BLUDISTE konci na Esc', s)
    vm.key('ret')
    vm.wait('PŘIPRAVEN')
    vm.type('cls\nsit\n')
    vm.wait('Ping a DNS')
    vm.shot('24-sit')
    vm.key('ret')
    vm.wait('Server [')
    vm.type('10.0.2.2\n')
    vm.wait('Klávesa = zpět', 20)
    check('má adresu 10.0.2.2' in vm.screen(), 'SIT', vm.screen())
    vm.key('spc')
    vm.wait('Moje adresa IP')
    vm.key('esc')
    vm.wait('PŘIPRAVEN')


def web(tmp):
    """Mistni HTTP a HTTPS server (self-signed); z VM je na 10.0.2.2."""
    velky = hashlib.sha256(b'x').digest() * 100000   # 3,2 MB

    class H(http.server.BaseHTTPRequestHandler):
        protocol_version = 'HTTP/1.1'

        def log_message(self, *a):
            pass

        def out(self, code, body, *headers, length=None):
            self.send_response(code)
            for h in headers:
                self.send_header(*h)
            self.send_header('Content-Length', str(len(body) if length is None else length))
            self.end_headers()
            self.wfile.write(body)
            self.close_connection = True

        def do_GET(self):
            p = self.path
            if p == '/velky.bin':
                self.out(200, velky)
            elif p == '/kusy':
                self.send_response(200)
                self.send_header('Transfer-Encoding', 'chunked')
                self.end_headers()
                for k in (b'prvni ', b'druhy ' * 1000, b'treti'):
                    self.wfile.write(b'%x\r\n' % len(k) + k + b'\r\n')
                self.wfile.write(b'0\r\n\r\n')
            elif p == '/presun':
                self.out(302, b'', ('Location', 'cesky.txt'))
            elif p == '/dokola':
                self.out(302, b'', ('Location', '/dokola'))
            elif p == '/useknuty':
                self.out(200, b'x' * 100, length=5000)
            elif p == '/cesky.txt':
                self.out(200, 'Žluťoučký kůň – „ahoj“'.encode())
            elif p == '/data.json':
                self.out(200, json.dumps({'jmena': ['Žofie', 'Jan'], 'n': -5, 'x': None, 'ok': True}).encode())
            elif p == '/':
                self.out(200, b'<html><title>Example Domain</title></html>')
            else:
                self.out(404, b'neni')

        def do_POST(self):
            b = self.rfile.read(int(self.headers['Content-Length']))
            js = json.loads(b) if 'json' in self.headers['Content-Type'] else None
            self.out(200, json.dumps({'json': js, 'data': b.decode(), 'typ': self.headers['Content-Type']}).encode())

    class S(http.server.ThreadingHTTPServer):
        daemon_threads = True

        def handle_error(self, *a):                 # odmitnuty certifikat, useknute spojeni
            pass

    a, b = S(('127.0.0.1', 0), H), S(('127.0.0.1', 0), H)
    subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-keyout', tmp + '/klic', '-out', tmp + '/cert',
                    '-days', '9', '-subj', '/CN=10.0.2.2'], check=True, capture_output=True)
    c = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    c.load_cert_chain(tmp + '/cert', tmp + '/klic')
    b.socket = c.wrap_socket(b.socket, server_side=True, do_handshake_on_connect=False)
    for s in (a, b):
        threading.Thread(target=s.serve_forever, daemon=True).start()
    return f'http://10.0.2.2:{a.server_port}', f'https://10.0.2.2:{b.server_port}', velky


def sit(vm):
    h, hs, velky = web(vm.tmp)
    vm.key('f12')
    s = vm.cmd('net')
    check('10.0.2.15' in s and '52:54:00:12:34:56' in s, 'NET: adresa z DHCP', s)
    vm.shot('25-net')
    s = vm.cmd('ping 10.0.2.2 2')
    check(s.count('Odpověď') >= 2 or s.count('ms') >= 2, 'PING', s)
    vm.shot('26-ping')
    t = time.time()
    vm.cmd(f'get {h}/velky.bin v.bin', 'velky.bin')
    vm.wait('Uloženo do', 60)
    s = vm.wait('PŘIPRAVEN')
    check('3 200 000' in s, f'GET 3,2 MB ({time.time() - t:.1f} s)', s)
    vm.cmd(f'get {h}/kusy kusy.txt', '6 011')
    s = vm.cmd(f'get {h}/presun p.txt', 'Uloženo')
    check('p.txt' in s, 'GET: presmerovani')
    check('Chyba' in vm.cmd(f'get {h}/nic x.txt', 'neexistuje'), 'GET: 404')
    check('Chyba' in vm.cmd(f'get {h}/dokola x.txt', 'mnoho'), 'GET: smycka presmerovani')
    check('Chyba' in vm.cmd(f'get {h}/useknuty x.txt', 'jen 100 z 5000'), 'GET: useknuty soubor se nevydava za cely')
    check('odmítl' in vm.cmd('get http://10.0.2.2:1/ x.txt', 'Chyba'), 'GET: zavreny port')
    s = vm.cmd('dir')
    check('X        TXT' not in s and 'STAHUJI' not in s, 'po chybe nezustane zadny soubor', s)
    vm.type('cls\n' + f'get {h}/ p.txt\n')
    vm.wait('Přepsat')
    vm.type('n')
    vm.wait('PŘIPRAVEN')
    check('důvěryhodná' in vm.cmd(f'get {hs}/velky.bin t.bin', 'Chyba'), 'HTTPS: cizi certifikat odmitnut')
    vm.cmd(f'get {hs}/velky.bin t.bin /k', None)
    s = vm.wait('Uloženo do', 60)
    check('neověřuje' in s and '3 200 000' in s, 'HTTPS s /K', s)
    vm.shot('27-get')
    # skript
    vm.type('copy con s.ks\n')
    vm.wait('Ctrl+Z')
    vm.type(f'''u = "{h}"
d = json_parse(http_get(u + "/data.json"))
print("A", d.jmena, d.n, d.x, d.ok)
r = json_parse(http_post(u + "/post", {{jmeno: d.jmena[0]}}))
print("B", r.json.jmeno == d.jmena[0], r.typ)
print("C", json_parse(http_post(u + "/post", "a=1")).data, http_get(u + "/presun"))
try {{ http_get(u + "/nic") }} catch e {{ print("D", e) }}
try {{ http_get("{hs}/") }} catch e {{ print("E", e) }}
print("F", download(u + "/kusy", "k2.txt"), ping("10.0.2.2") >= 0, ip(), resolve("10.0.2.2"))
''')
    vm.key('ctrl-z')
    vm.type('cls\ns\n')
    s = vm.wait('\nF ', 20)
    for line in ('A [Žofie, Jan] -5 null 1', 'B 1 application/json', 'C a=1 Žluťoučký kůň - "ahoj"',
                 'D Server vrátil chybu 404', 'E Zabezpečení: certifikát nevydala', 'F 6011 1 10.0.2.15 10.0.2.2'):
        check('\n' + line in s, 'skript: ' + line[:30], s)


def zkus_kartu(karta, jmeno, vypinac=False, **kw):
    """Start s jinou sitovou kartou: adresa, ping, stazeni 3,2 MB; pak pripadne vypnuti tlacitkem."""
    with tempfile.TemporaryDirectory() as tmp:
        img = os.path.join(tmp, 'disk.img')
        subprocess.run(['sh', HERE + '/mkimg.sh', BOOT, KERNEL, img], check=True, stdout=subprocess.DEVNULL)
        h, _, velky = web(tmp)
        vm = boot(img, tmp, card=karta, **kw)
        try:
            vm.key('f12')
            s = vm.cmd('net')
            check(jmeno in s and '10.0.2.15' in s and '52:54:00:12:34:56' in s and 'připojen' in s, f'{karta}: adresa z DHCP', s)
            check(vm.cmd('ping 10.0.2.2 2').count('ms') >= 2, f'{karta}: ping')
            t = time.time()
            vm.cmd(f'get {h}/velky.bin v.bin', 'velky.bin')
            vm.wait('Uloženo do', 60)
            s = vm.wait('PŘIPRAVEN')
            check('3 200 000' in s, f'{karta}: stazeni 3,2 MB ({time.time() - t:.1f} s)', s)
            if vypinac:
                vm.type('edit prace.txt\n')
                vm.wait('VKLÁDÁNÍ')
                vm.type('rozepsana prace')
                vm.qmp('system_powerdown')
                check(vm.p.wait(timeout=15) == 0, 'vypinaci tlacitko vypne pocitac')
                vm = boot(img, tmp, card=karta, **kw)
                vm.wait('F6 obnoví relaci')
                vm.key('f6')
                vm.wait('rozepsana prace')
                check(True, '... a rozepsana prace zustala v relaci')
                vm.keys('esc')
                vm.wait('Neuložené')
                vm.type('n')
                s = vm.cmd('log', 'vypnutí tlačítkem')
                check('Neznámý' not in s, '... v protokolu je zaznam')
        finally:
            if vm.p.poll() is None:
                vm.quit()
        check(mt('mcopy', '-i', img, '::/V.BIN', '-') == velky, f'{karta}: obsah souboru sedi')


def karty(vm):
    zkus_kartu('virtio-net-pci', 'VirtIO', True)
    zkus_kartu('rtl8139', 'RTL8139')


def karty2(vm):
    zkus_kartu('virtio-net-pci,disable-legacy=on', 'VirtIO')
    zkus_kartu('e1000e', '82574L', extra=('-machine', 'q35'))


def stazene(img, tmp):
    velky = hashlib.sha256(b'x').digest() * 100000
    for f, chci in (('V.BIN', velky), ('T.BIN', velky), ('KUSY.TXT', b'prvni ' + b'druhy ' * 1000 + b'treti'),
                    ('P.TXT', 'Žluťoučký kůň – „ahoj“'.encode())):
        check(mt('mcopy', '-i', img, '::/' + f, '-') == chci, 'stazeny soubor je bajt po bajtu stejny: ' + f)


def internet(vm):
    """Skutecny internet; bez pripojeni hostitele se preskoci."""
    try:
        socket.create_connection(('example.com', 443), 5).close()
    except OSError:
        print('  --   internet preskocen, hostitel neni pripojen', flush=True)
        return
    vm.key('f12')
    check('Uloženo' in vm.cmd('get https://example.com/ a.htm', 'bajtů'), 'https://example.com s overenim certifikatu')
    check('Uloženo' in vm.cmd('get http://example.com/ b.htm', 'bajtů'), 'http://example.com')
    s = vm.cmd('nslookup neexistuje.invalid', 'Chyba')
    check('neexistuje' in s, 'DNS: neznamy server', s)


def terminal(vm):
    """F9 v editoru: terminal dole, pri input() v nem je klavesnice."""
    pane = lambda: okna(vm)[2]
    text = lambda: okna(vm)[0]
    vm.key('f12')
    vm.type('edit vstup.ks\n')
    vm.wait('VKLÁDÁNÍ')
    vm.type('jmeno = input("Jmeno: ")\nprint("Ahoj", jmeno, height())\nfor i = 1 to 50 { print("radek", i) }\nprint(chyba)\n')
    vm.key('f9')
    s = vm.wait('čeká na vstup')
    check('Jmeno:' in pane() and 'jmeno = input(' in text(), 'F9: terminal dole, text nahore', s)
    vm.shot('28-terminal' if vm.w > 80 else '29-terminal-text')
    vm.type('Eva\n')
    vm.wait('Řádek 4/')
    s = vm.wait('F7 = terminál')
    check('radek 50' in pane() and 'Neznámá proměnná chyba' in pane() and 'radek 50' not in text(), 'vystup jen dole, skok na chybu', s)
    check('jmeno = input(' in text(), 'editor zustal nahore', s)
    check('Eva' not in text(), 'psani slo do terminalu, ne do textu', s)
    check(vm.screen().split('\n')[-1].strip() == 'Řádek 4/5  Sloupec 1', 'dole je jen radek a sloupec', vm.screen())
    vm.type('print("oprava") # ')
    vm.wait('print("oprava") # ')
    vm.key('f9')
    vm.wait('čeká na vstup')
    vm.key('ctrl-c')
    vm.wait('Přerušeno')
    vm.wait('F7 = terminál')
    check(True, 'Ctrl+C v terminalu vrati do editoru')

    # opakovane prechazeni nesmi pridavat radky ani ztratit rozepsany prikaz
    vm.key('f7')
    vm.wait('F7Zavřít')
    vm.type('echo ru')
    vm.wait('>echo ru')
    pred = pane()
    for zpet, tam in (('esc', None), ('alt-t', 'alt-t'), ('ctrl-tab', 'f7')):
        if zpet == 'esc':                           # rozepsany radek Esc nejdriv smaze, proto jinudy
            continue
        vm.key(zpet)
        vm.wait('VKLÁDÁNÍ')
        vm.key(tam)
        vm.wait('F7Zavřít')
    check(pane() == pred, 'prechod do editoru a zpet terminal neposune', pred + '-----' + pane())
    vm.type('cne\n')
    check('\nrucne\n' in cekej(lambda: '\nrucne\n' in pane() and pane(), 'echo'), 'rozepsany prikaz slo dokoncit')
    pred = pane()
    for _ in range(3):
        vm.key('esc')
        vm.wait('VKLÁDÁNÍ')
        vm.key('f7')
        vm.wait('F7Zavřít')
    check(pane() == pred, 'Esc a F7 neodradkuji', pred + '-----' + pane())

    # okraj aktivniho okna blika, ostatni ne
    def blika(y):
        return len({vm.raw()[(y * vm.w + vm.w - 1) * 2:][:2] for _ in range(24) if not time.sleep(.06)}) == 2
    dole = vm.h - 1 - vm.h // 3 + 2
    check(blika(dole) and not blika(5), 'blika okraj terminalu')
    vm.key('alt-t')
    vm.wait('VKLÁDÁNÍ')
    check(blika(5) and not blika(dole), 'po Alt+T blika okraj editoru')
    vm.key('f7')
    vm.wait('F7Zavřít')

    vm.type('kc\n')
    vm.wait('  volno ')
    vm.key('esc')
    vm.wait('F7Zavřít')
    cekej(lambda: 'rucne' in pane() and 'jmeno = input(' in text(), 'terminal se neobnovil')
    check(True, 'celoobrazovkovy program se vrati do terminalu', vm.screen())
    vm.type('edit novy.txt\n')
    s = vm.wait('2 NOVY.TXT')
    check('1 VSTUP.KS' in s and 'VKLÁDÁNÍ' in s, 'EDIT z terminalu otevre zalozku', s)
    vm.key('ctrl-w')
    vm.wait('jmeno = input(')
    vm.type('X')
    vm.wait('# Xprint(chyba)')
    vm.key('f7')
    vm.wait('F7Zavřít')
    vm.key('f7')
    vm.wait('VKLÁDÁNÍ')
    check(pane() == '', 'F7 terminal zavre', vm.screen())
    vm.key('f7')
    cekej(lambda: 'rucne' in pane(), 'zavreny terminal si pamatuje obsah')
    vm.keys('esc', 'f2', 'esc')
    vm.wait('PŘIPRAVEN')
    vm.type('cls\n')
    for i in range(3):
        vm.type(f'echo a{i}\n')
    check('\na2\n' in vm.wait('\na2'), 'terminal shellu ma zase celou obrazovku')
    # nadpis uprostred nahore klouze vsude
    seen = {row(vm, 0)[29:-26] for _ in range(30) if not time.sleep(.1)}
    check(len(seen) > 3 and any('C:\\' in x for x in seen), 'shell: nadpis nahore klouze', seen)


def terminal_text(vm):
    terminal(vm)


def textovy_rezim(vm):
    """Karta bez Bochs VBE: system musi zustat v 80x25 a normalne fungovat."""
    commander(vm)


def grafika(vm):
    f = os.path.join(vm.tmp, 's.ppm')
    vm.qmp('screendump', filename=f)
    d = open(f, 'rb').read()
    check(d[:15].split()[1:3] == [b'1024', b'768'], 'rozliseni 1024x768', d[:15])
    vm.key('f12')
    # dlouha cesta v hlavicce roluje, kratka stoji
    vm.type('cls\n')
    for _ in range(12):
        vm.type('md adresar8\ncd adresar8\n')
    vm.wait('PŘIPRAVEN')
    time.sleep(1)
    check(vm.screen().count('ADRESAR8') >= 11, 'hluboka cesta')
    vm.key('f2')
    vm.wait('  volno ')
    seen = {row(vm, 1)[:60] for _ in range(50) if not time.sleep(.1)}
    check(len(seen) > 5, 'KC: dlouha cesta v panelu roluje', seen)
    vm.shot('17-dlouha-cesta')
    vm.key('esc')
    vm.wait('PŘIPRAVEN')


WEB = 'https://example.com'                         # priklady z navodu si pri testu sahnou na mistni server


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
        put(f'D{i}', re.sub(r'https://(example\.com|httpbin\.org)/', WEB + '/', d[5]) + f'append("OK.TXT", "{i} ")\n')
    for k in (0, 1):
        put(f'VSE{k}', f'for i = {k} to {len(docs()) - 1} step 2 {{ run("RUN D" + i) }}\nwhile keyhit() != "" {{ }}\n'
            'cls()\nprint("VSECHNO HOTOVO")\nsleep(3000)\n')
    put('X', 'x = 1\nprint(sub("abc", 1))\n')


def priklady(vm):
    projdi_priklady(vm, 0)


def priklady2(vm):
    projdi_priklady(vm, 1)


def projdi_priklady(vm, k):
    src = open(HERE + '/../kernel/script.c', encoding='utf-8').read()
    names = set(re.findall(r'\{ "(\w+)", \d+, \w+, f_', src))
    check(len(names) > 50 and names <= {d[1] for d in docs()}, 'navod popisuje vsechny funkce', names - {d[1] for d in docs()})
    vm.key('f12')
    vm.type(f'vse{k}\n')
    for _ in range(300):                            # Enter obslouzi okna, input() a key()
        if 'VSECHNO HOTOVO' in vm.screen():
            break
        vm.key('ret')
        time.sleep(.15)
    vm.wait('VSECHNO HOTOVO')
    vm.wait('PŘIPRAVEN')
    time.sleep(.3)
    vm.cmd('type ok.txt')
    done = set(vm.raw()[::2].decode('cp852').split())       # radky se zalamuji i uvnitr cisel
    bad = [d[1] for i, d in enumerate(docs()) if i % 2 == k and str(i) not in done and d[1] != 'exit']
    check(not bad, f'priklady z navodu funguji, {k + 1}. pulka z {len(docs())}', bad)


def navod(vm):
    """F6 v editoru otevrenem z Commanderu."""
    right = lambda: okna(vm)[1]
    left = lambda: okna(vm)[0]
    vm.key('f12')
    vm.key('f2')
    vm.wait('  volno ')
    vm.type('x')
    vm.key('f4')
    vm.wait('VKLÁDÁNÍ')
    vm.keys('down', *['right'] * 7, 'f6')            # kurzor na "sub"
    vm.wait('Vrátí část textu.')
    time.sleep(.3)
    s = right()
    check('sub(text, od, delka)' in s and 'záporné od' in s and 'print(sub(s, 0, 6)' in s, 'F6 otevre navod u slova pod kurzorem', s)
    check('\nx = 1\nprint(sub("abc", 1))' in left(), 'editor zustal vlevo', left())
    vm.shot('18-navod' if vm.w > 80 else '19-navod-text')
    seen = {row(vm, 0)[29:-26] for _ in range(40) if not time.sleep(.1)}
    check(len(seen) > 5 and any('C:\\X.KS' in x for x in seen), 'nahore klouze cela cesta', seen)
    seen = {row(vm, 2)[-40:] for _ in range(40) if not time.sleep(.1)}
    check(len(seen) > 5, 'nadpis panelu klouze', seen)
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
    vm.wait('VKLÁDÁNÍ')
    s = left()
    check('print(sub("abc", 1))\nvek = 18\nif vek < 15 {\n    print("dítě")' in s, 'Enter vlozi priklad pod radek', s)
    vm.type('# psani')
    vm.wait('# psani')
    vm.key('f9')
    cekej(lambda: '\nbc\ndospělý\n' in okna(vm)[2], 'vlozeny priklad jde rovnou spustit dole v terminalu')
    check('if podmínka' in right(), 'panel zustal otevreny', right())
    vm.keys('f6', 'f6')
    cekej(lambda: right() == '', 'F6 navod zavre')
    vm.key('esc')
    vm.wait('  volno ')
    vm.key('esc')
    vm.wait('PŘIPRAVEN')


def navod_text(vm):
    navod(vm)


def menu(vm):
    """F8: nabidka, slova, dokumentace HTML/CSS/JS, sablony."""
    left, right = lambda: okna(vm)[0], lambda: okna(vm)[1]
    vm.key('f12')
    vm.type('edit web\\menu.htm\n')
    vm.wait('VKLÁDÁNÍ')
    vm.key('f8')
    s = vm.wait('KalashScript Docs')
    for x in ('Slova', 'HTML Docs', 'CSS Docs', 'JS Docs', 'Šablony', 'Nový editor', 'Nový terminál'):
        check(x in s, 'Menu: ' + x, s)
    vm.shot('31-menu' if vm.w > 80 else '32-menu-text')
    seen = {row(vm, 2)[vm.w // 2:] for _ in range(60) if not time.sleep(.1)}
    check(len(seen) > 5 and any('Menu' in x for x in seen), 'nadpis Menu klouze', seen)
    for key, titul, heslo, zapis_ in (('h', 'HTML', 'img', '<img src='), ('c', 'CSS', 'display', 'display:'), ('j', 'JS', 'fetch', 'fetch(')):
        vm.keys(key, 'ret')
        vm.wait(titul + ' Docs')
        for _ in range(90):
            if re.search(r'\n +\W? *' + heslo, right()) and zapis_ in right().split('─')[-1]:
                break
            vm.key(heslo[0])
            time.sleep(.06)
        check(zapis_ in right().split('─')[-1] and 'Příklad' in right(), f'{titul} Docs: {heslo}', right())
        if vm.w > 80:
            vm.shot('33-docs-' + key)
        vm.key('esc')
        vm.wait('Nový editor')
    vm.keys('home', 'ret')
    vm.wait('Čeština')
    vm.type('prot')
    vm.wait('protože')
    vm.key('down')
    vm.keys('up', 'ret', 'ret')
    cekej(lambda: '\nprotože protože\n' in left(), 'slova se vkladaji s mezerou')
    cekej(lambda: 'Začíná na: prot' in right(), 'panel slov zustava otevreny')
    vm.keys('esc', 'right')
    vm.wait('Angličtina')
    vm.type('beca')
    vm.wait('because')
    vm.shot('34-slova' if vm.w > 80 else '35-slova-text')
    vm.keys('esc', 'esc')
    vm.wait('Nový editor')
    vm.type('ss')                                    # Slova -> Sablony
    vm.keys('home', *['down'] * 5, 'ret')
    vm.wait('celá prázdná stránka')
    vm.key('ret')
    vm.wait('VKLÁDÁNÍ')
    check('<!doctype html>' in left() or '</html>' in left(), 'sablona se vlozi do textu', left())
    vm.keys('f8', 'f8')
    vm.wait('VKLÁDÁNÍ')
    check(right() == '', 'F8 panel zavre', vm.screen())
    # F6 pozna jazyk uvnitr HTML
    vm.keys('ctrl-a', 'delete')
    vm.type('<style>\n.a { display: grid; }\n</style>\n<table>')
    vm.keys('up', 'up', 'home', *['right'] * 7, 'f6')
    vm.wait('CSS Docs')
    vm.wait('display:')
    vm.keys('esc', 'esc')
    vm.wait('VKLÁDÁNÍ')
    vm.keys('down', 'down', 'home', 'right', 'right', 'f6')
    vm.wait('HTML Docs')
    vm.wait('</table>')
    check('<table>' in right(), 'F6: jazyk podle mista v souboru', right())
    vm.keys('f6', 'f10', 'right', 'ret')
    vm.wait('PŘIPRAVEN')


def menu_text(vm):
    menu(vm)


def zalozky(vm):
    """Zalozky editoru a terminalu, Ctrl+O, cerveny KalashScript."""
    text, panel, pane = (lambda i: lambda: okna(vm)[i])(0), (lambda i: lambda: okna(vm)[i])(1), (lambda i: lambda: okna(vm)[i])(2)
    vm.key('f12')
    vm.type('cd skripty\nedit ahoj.ks\n')
    vm.wait('1 AHOJ.KS')
    vm.keys('f8', 'n', 'ret')                        # Menu -> Novy editor
    vm.wait('2 Nový')
    vm.type('had.ks')
    vm.key('ctrl-o')
    s = vm.wait('2 HAD.KS')
    check('# Had:' in text(), 'Ctrl+O otevre soubor podle napsaneho jmena', s)
    vm.key('ctrl-n')
    vm.wait('3 Nový')
    vm.key('ctrl-o')
    vm.wait('vyberte soubor')
    vm.type('p')                                     # PISKVOR.KS
    vm.wait('PISKVOR')
    vm.key('ret')
    s = vm.wait('3 PISKVOR.KS')
    check('iškvor' in text() and (vm.w == 80 or s.split('\n')[2].count('KS') == 3), 'Ctrl+O s prazdnym editorem: vyber v Commanderu', s)
    vm.key('ctrl-n')
    vm.type('neni.css')
    vm.key('ctrl-o')
    vm.wait('Vytvořit ho?')
    vm.key('ret')
    vm.wait('4 NENI.CSS')
    vm.keys('ctrl-1')
    cekej(lambda: 'Jak se' in text(), 'Ctrl+1')
    vm.keys('ctrl-spc')
    cekej(lambda: '# Had:' in text(), 'Ctrl+mezera')
    check(True, 'Ctrl+cislo a Ctrl+mezera prepinaji zalozky editoru')
    # EDIT stejneho souboru ho neotevre dvakrat
    vm.keys('ctrl-4')
    vm.key('f8')
    vm.wait('Přejmenovat')
    vm.keys('p', 'ret')                              # Prejmenovat zalozku
    vm.wait('Jméno záložky')
    vm.keys(*['backspace'] * 10)
    vm.type('velmi dlouhe jmeno\n')
    vm.wait('4 velmi dlouhe')
    seen = {row(vm, 2) for _ in range(40) if not time.sleep(.1)}
    check(len(seen) > 5, 'dlouhe jmeno zalozky roluje', seen)
    vm.keys('esc')
    vm.wait('VKLÁDÁNÍ')

    # terminaly
    vm.keys('ctrl-t')
    vm.wait('KalashScript (červený)')
    vm.keys('down', 'ret')
    vm.wait('Jméno záložky')
    vm.keys(*['backspace'] * 12)
    vm.type('pokus\n')
    vm.wait('1 pokus')
    vm.wait('KS C:\\SKRIPTY>')
    y = vm.h - 1 - vm.h // 3 + 3
    check(vm.raw()[(y * vm.w + 5) * 2 + 1] >> 4 == 4, 'terminal KalashScriptu je cerveny')
    def rekni(radek, ceka):
        vm.type(radek + '\n')
        cekej(lambda: ceka in pane(), f'{radek!r} -> {ceka!r}' + pane())
    rekni('x = 20', 'x = 20\nKS C:')
    rekni('x + 1', '\n21\nKS C:')
    rekni('func dva(n) {', '>>')
    rekni('return n * 2\n}\ndva(x)', '\n40\nKS C:')
    rekni('"a" + x + [1, 2][0]', '\na201\n')
    check(True, 'KalashScript: promenne a funkce zustavaji')
    rekni('func dva(n) { return n * 3 }\ndva(x)', '\n60\n')
    check(True, 'funkci lze zadat znovu')
    rekni('neni(1)', '\nNeznámá funkce neni\nKS C:')
    rekni('1 / 0', '\nDělení nulou\nKS C:')
    rekni('ver', 'KalashOS, verze')
    rekni('zaloha', 'ZALOHA')
    rekni('x', '>x\n20\n')
    check(True, 'prikazy shellu, skripty a chyby v KalashScriptu')
    vm.type('cls\nn = input("kolik? ")\n')
    vm.wait('čeká na vstup')
    rekni('5\nint(n) + 1', '\n6\n')
    vm.type('while true { }\n')
    vm.wait('běží')
    vm.key('ctrl-c')
    vm.wait('Přerušeno')
    check(True, 'KalashScript: input a Ctrl+C')
    vm.shot('36-kscript' if vm.w > 80 else '37-kscript-text')

    for i in range(4):
        vm.key('ctrl-t')
        vm.wait('Příkazový řádek')
        vm.key('ret')
        vm.wait('Jméno záložky')
        vm.key('ret')
        vm.wait(f'{i + 2} Terminál {i + 2}')
    vm.key('ctrl-t')
    vm.wait('nejvýš 5')
    vm.key('ret')
    vm.type('cd \\\necho paty\n')
    cekej(lambda: '\npaty\n' in pane(), 'paty terminal')
    vm.key('ctrl-spc')
    cekej(lambda: 'Přerušeno' in pane(), 'Ctrl+mezera z posledniho na prvni')
    vm.type('x\n')
    cekej(lambda: '>x\n20\n' in pane(), 'promenne')
    vm.keys('ctrl-2')
    cekej(lambda: pane().strip() == 'C:\\SKRIPTY>', 'kazdy terminal ma svou slozku')
    vm.keys('ctrl-5')
    cekej(lambda: '\npaty\n' in pane(), 'Ctrl+5')
    check(True, 'pet terminalu, kazdy ma svuj obsah, slozku a promenne')
    vm.keys('ctrl-w', 'ctrl-1', 'ctrl-w')
    cekej(lambda: 'pokus' not in vm.screen(), 'zavreni zalozky terminalu')
    vm.key('esc')
    vm.wait('VKLÁDÁNÍ')
    vm.keys('esc')
    vm.wait('všemi záložkami (4)')
    vm.key('ret')
    vm.wait('PŘIPRAVEN')

    # totez v hlavnim terminalu
    vm.type('cls\n')
    vm.key('ctrl-t')
    vm.wait('KalashScript (červený)')
    vm.keys('down', 'ret')
    vm.wait('Jméno záložky')
    vm.key('ret')
    s = vm.wait('2 KScript 2')
    check('Tabs' in row(vm, 1) and '1 Terminál 1' in row(vm, 1), 'zalozky v hlavnim terminalu', s)
    vm.type('sum(range(1, 5))\n')
    cekej(lambda: '\n15\nKS C:\\SKRIPTY>' in vm.screen(), 'KalashScript v hlavnim terminalu')
    vm.keys('ctrl-1')
    vm.wait('\nC:\\SKRIPTY>')
    vm.keys('ctrl-spc', 'ctrl-w')
    cekej(lambda: 'Tabs' not in vm.screen(), 'zavreni')
    vm.wait('PŘIPRAVEN')


def zalozky_text(vm):
    zalozky(vm)


def autorun(vm):
    """Terminal ve slozce otevreneho souboru, Autorun po ulozeni."""
    text, pane = lambda: okna(vm)[0], lambda: okna(vm)[2]
    vyzva = lambda: pane().rstrip().split('\n')[-1]
    ceka = lambda co: cekej(lambda: vyzva() == co, f'vyzva {co!r}: ') and check(True, 'terminal: ' + co)
    vm.key('f12')
    vm.type('md pokus\nedit skripty\\ahoj.ks\n')
    vm.wait('1 AHOJ.KS')
    vm.key('f7')
    ceka('C:\\SKRIPTY>')
    check(pane().strip() == 'C:\\SKRIPTY>', 'jedina vyzva', pane())
    vm.key('esc')
    vm.wait('VKLÁDÁNÍ')
    vm.key('ctrl-n')                                 # soubor v jine slozce: vyzva se prepise na miste
    vm.type('\\pokus\\a.ks')
    vm.key('ctrl-o')
    vm.wait('Vytvořit ho?')
    vm.key('ret')
    vm.wait('2 A.KS')
    vm.key('alt-t')
    ceka('C:\\POKUS>')
    check(pane().strip() == 'C:\\POKUS>', 'zmena slozky neodradkuje', pane())
    vm.type('cd \\web\n')
    ceka('C:\\WEB>')
    vm.keys('esc', 'ctrl-1')
    cekej(lambda: 'Jak se' in text(), 'prvni zalozka')
    vm.key('alt-t')
    vm.wait('F7Zavřít')
    ceka('C:\\WEB>')                                 # CD uzivatele plati
    vm.keys('f7')
    vm.wait('VKLÁDÁNÍ')
    vm.keys('f7')
    ceka('C:\\SKRIPTY>')                             # nove otevreny je zase u souboru
    vm.type('ec')
    vm.key('alt-t')
    vm.wait('VKLÁDÁNÍ')
    vm.keys('ctrl-2')
    cekej(lambda: text().strip() == '', 'druha zalozka')
    vm.key('alt-t')
    vm.wait('F7Zavřít')
    vm.type('ho')
    ceka('C:\\SKRIPTY>echo')                         # rozepsany prikaz zustane, kde je
    vm.keys('esc', 'esc')
    vm.wait('VKLÁDÁNÍ')
    vm.key('ctrl-t')
    vm.wait('Příkazový řádek')
    vm.keys('down', 'ret')
    vm.wait('Jméno záložky')
    vm.key('ret')
    vm.wait('2 KScript 2')
    ceka('KS C:\\POKUS>')
    vm.key('ctrl-w')
    cekej(lambda: 'KScript 2' not in vm.screen(), 'zavreni')
    vm.keys('f7')
    vm.wait('VKLÁDÁNÍ')

    # Autorun
    vm.type('print("jedna", 6 * 7)')
    vm.key('f2')
    vm.wait('ULOŽENO')
    check(pane() == '', 'vypnuty Autorun nic nespousti', vm.screen())
    vm.key('f8')
    vm.wait('Autorun')
    vm.shot('40-autorun' if vm.w > 80 else '41-autorun-text')
    vm.keys('a', 'ret')
    vm.wait('ZAPNUTO')
    vm.key('f8')
    vm.wait('VKLÁDÁNÍ')
    vm.key('f2')
    cekej(lambda: '\njedna 42\n' in pane(), 'spusteni po F2')
    ceka('C:\\POKUS>')
    check('ULOŽENO' in vm.screen() and pane().count('jedna 42') == 1, 'po ulozeni se skript spusti jednou', vm.screen())
    vm.keys('end', 'ret')
    vm.type('print(neni)')
    vm.keys('home', 'ctrl-s')
    vm.wait('CHYBA, ŘÁDEK 2')
    check('Neznámá proměnná neni' in pane() and 'Řádek 2/2  Sloupec 1' in vm.screen(), 'chyba je v terminalu i ve stavu, kurzor stoji', vm.screen())
    vm.shot('42-autorun-chyba' if vm.w > 80 else '43-autorun-chyba-text')
    vm.type('x = input("jak? ") #')
    vm.key('f2')
    vm.wait('čeká na vstup')
    vm.type('dobre\n')
    vm.wait('F7 = terminál')
    vm.type('Q')
    cekej(lambda: '#Qprint(neni)' in text(), 'psani po skriptu patri editoru')
    check('jak? dobre' in pane(), 'vstup skriptu sel do terminalu', pane())
    vm.key('f9')                                     # F9 uklada samo a nesmi spustit dvakrat
    vm.wait('čeká na vstup')
    vm.type('jednou\n')
    vm.wait('F7 = terminál')
    time.sleep(.5)
    check('čeká na vstup' not in vm.screen() and pane().count('jak? jednou') == 1, 'F9 spusti skript jen jednou', pane())
    vm.keys('ctrl-n')                                # obycejny text se jen ulozi
    vm.type('poznamka')
    vm.key('f2')
    vm.wait('Název souboru')
    vm.type('p.txt\n')
    vm.wait('ULOŽENO')
    pred = pane()
    vm.key('ctrl-n')
    vm.type('<p>stranka')
    vm.key('f5')
    vm.wait('Název souboru')
    vm.type('\\pokus\\s.htm\n')
    vm.wait('S.HTM', 30)
    vm.wait('Otevřete v prohlížeči', 30)
    vm.key('ret')
    vm.type('X')
    vm.key('f2')
    vm.wait('ULOŽENO')
    check('Otevřete' not in vm.screen() and pane() == pred, 'stranka: adresa jen poprve, pak se obnovuje sama', vm.screen())
    vm.key('f10')
    vm.wait('PŘIPRAVEN')
    check('autorun=1' in vm.cmd('type \\system\\settings.cfg', 'autorun'), 'Autorun je ulozeny na disku')
    vm.type('serve /stop\n')
    vm.type('cls\n')


def autorun_text(vm):
    autorun(vm)


def autorun_po(img, tmp):
    vm = boot(img, tmp)
    vm.key('f12')
    vm.type('edit pokus\\b.bat\n')
    vm.wait('VKLÁDÁNÍ')
    vm.type('@echo ze souboru')
    vm.key('f2')
    cekej(lambda: '\nze souboru\n' in okna(vm)[2], 'BAT po restartu')
    check(True, 'Autorun prezije restart a spousti i .BAT')
    vm.key('f8')
    vm.wait('Autorun')
    vm.keys('a', 'ret')
    vm.wait('Autorun')
    vm.keys('f8', 'f10')
    vm.wait('PŘIPRAVEN')
    check('autorun=0' in vm.cmd('type \\system\\settings.cfg', 'autorun'), 'vypnuti se taky ulozi')
    return vm


def inteligence(vm):
    text = lambda: okna(vm)[0]
    vm.key('f12')
    vm.type('edit doplnuj.htm\n')
    vm.wait('VKLÁDÁNÍ')
    vm.type('<di')
    time.sleep(.3)
    check('dialog' not in vm.screen(), 'vypnuta inteligence nic nenabizi')
    vm.keys('backspace', 'backspace', 'backspace', 'f8')
    vm.wait('VYPNUTO')
    vm.keys('i', 'ret')
    vm.wait('ZAPNUTO')
    vm.keys('f8')
    vm.type('<di')
    vm.wait('dialog')
    vm.key('tab')
    vm.type(' cla')
    vm.wait('class')
    vm.keys('tab', 'b', 'o', 'x', 'end')
    vm.type('>')
    cekej(lambda: '\n<div class="box"></div>\n' in text(), 'znacka, atribut a koncova znacka')
    check(True, 'HTML: Tab doplni znacku i atribut, > prida koncovou')
    vm.key('ret')
    cekej(lambda: '\n<div class="box">\n\n</div>' in text(), 'Enter mezi znackami')
    vm.type('Dnes je dob')
    s = vm.wait('dobře')
    vm.shot('38-inteligence')
    vm.key('tab')
    vm.type(' a protoz')
    vm.wait('protože')
    vm.key('tab')
    cekej(lambda: '  Dnes je dobře a protože' in text(), 'cesky slovnik i bez hacku')
    check(True, 'cestina: doplni i s hacky')
    vm.type('. I know that you are the most beau')
    vm.wait('beautiful')
    vm.keys('tab', 'end', 'ret')
    check('most beautiful' in text(), 'anglicky slovnik podle okolnich slov', text())
    vm.type('dobre')
    vm.wait('dobře')
    vm.key('esc')
    cekej(lambda: '  dobre\n' in text() and 'dobře' not in text().split('beautiful')[1], 'Esc skryje navrh')
    check('VKLÁDÁNÍ' in vm.screen(), 'Esc navrh skryje a editor nezavre', text())
    vm.key('ctrl-n')
    vm.wait('Nový')
    vm.type('styl.css')
    vm.key('ctrl-o')
    vm.wait('Vytvořit')
    vm.key('ret')
    vm.wait('2 STYL.CSS')
    vm.type('.karta {\nborder-r')
    vm.wait('border-radius')
    vm.keys('ctrl-down')
    vm.keys('ctrl-up', 'esc', *['backspace'] * 8)
    vm.type('disp')
    vm.wait('display')
    vm.key('tab')
    vm.wait('inline-block')
    vm.type('gr')
    vm.key('tab')
    cekej(lambda: '\n.karta {\n  display: grid;\n}' in text(), 'CSS: vlastnost a hodnota')
    check(True, 'CSS: vlastnosti, hodnoty a zavorky')
    vm.key('ctrl-n')
    vm.type('app.js')
    vm.key('ctrl-o')
    vm.wait('Vytvořit')
    vm.key('ret')
    vm.wait('3 APP.JS')
    vm.type('const tlacitko = document.querys')
    vm.wait('querySelectorAll')
    vm.key('tab')
    vm.type("'.karta')")                             # uvozovky a zavorka se zavrou samy
    vm.key('end')
    vm.type(';\ntla')
    vm.wait('tlacitko')
    vm.key('tab')
    cekej(lambda: "\nconst tlacitko = document.querySelector('.karta');\ntlacitko\n" in text(), 'JS')
    check(True, 'JS: metody za teckou a jmena z textu')
    vm.key('ctrl-a')
    vm.key('delete')
    vm.keys('f2', 'ctrl-1', 'f2')
    vm.wait('ULOŽENO')
    vm.keys('ctrl-2', 'f2')
    vm.wait('ULOŽENO')
    vm.key('f10')
    vm.wait('PŘIPRAVEN')
    check('inteligence=1' in vm.cmd('type \\system\\settings.cfg', 'inteligence'), 'volba je hned na disku')
    s = vm.cmd('dir \\system\\slova')
    check('CS_WORDS' in s and 'EN_WORDS' in s, 'slovniky jsou na disku', s)
    vm.cmd('echo zzkalash > \\system\\slova\\XX_WORDS.TXT')


def inteligence_po(img, tmp):
    vm = boot(img, tmp)
    vm.key('f12')
    vm.type('edit pis.txt\n')
    vm.wait('VKLÁDÁNÍ')
    vm.type('proto')
    vm.wait('protože')
    vm.key('esc')
    vm.type(' zzk')
    vm.wait('zzkalash')
    check(True, 'inteligence prezije restart a zna vlastni slovnik')
    vm.key('f8')
    vm.wait('ZAPNUTO')
    vm.keys('i', 'ret')
    vm.wait('VYPNUTO')
    vm.keys('f8', 'f10', 'right', 'ret')
    vm.wait('PŘIPRAVEN')
    check('inteligence=0' in vm.cmd('type \\system\\settings.cfg', 'inteligence'), 'vypnuti se taky ulozi')
    return vm


def pomucky(vm):
    """Zkratky, kontrola, zformatovani, komentare, vraceni zmen, nahrazeni, nahled."""
    text = lambda: okna(vm)[0]
    je = lambda co, popis: check(cekej(lambda: co in text(), popis + '\n' + repr(co) + text(), 10), popis)
    vm.key('f12')
    vm.type('edit \\web\\zk.htm\n')
    vm.wait('VKLÁDÁNÍ')
    vm.type('ul>li.bod*2>a{Odkaz $}')
    vm.key('tab')
    je('\n<ul>\n  <li class="bod">\n    <a href="">Odkaz 1</a>\n  </li>\n  <li class="bod">\n    <a href="">Odkaz 2</a>\n  </li>\n</ul>\n', 'zkratka se rozbali')
    vm.key('ctrl-z')
    je('\nul>li.bod*2>a{Odkaz $}\n', 'Ctrl+Z vrati zkratku')
    vm.key('ctrl-r')
    je('Odkaz 2', 'Ctrl+R zmenu zopakuje')
    vm.keys('ctrl-a', 'delete')
    vm.type('<div>\n<p>text\n<b>tucne</p>\n</div>\n')
    vm.key('ctrl-b')
    s = vm.wait('Značka <b> není uzavřená')
    check('Řádek 3:' in s, 'kontrola HTML', s)
    vm.key('ret')
    vm.wait('Řádek 3/')
    vm.key('end')
    vm.keys('left', 'left', 'left', 'left')
    vm.type('</b>')
    vm.key('ctrl-b')
    vm.wait('žádná chyba')
    vm.key('ret')
    vm.key('ctrl-p')
    je('\n<div>\n  <p>text\n    <b>tucne</b></p>\n</div>\n', 'zformatovani HTML')
    vm.key('ctrl-z')
    je('\n<div>\n<p>text\n<b>tucne</b></p>\n', 'zformatovani jde vratit najednou')
    vm.keys('ctrl-home', 'down', 'ctrl-k')
    je('\n<!-- <p>text -->\n', 'zakomentovani')
    vm.key('ctrl-k')
    je('\n<div>\n<p>text\n', 'odkomentovani')
    vm.keys('shift-down', 'shift-down', 'tab')
    je('\n  <p>text\n  <b>tucne</b></p>\n</div>', 'Tab odsadi vyber')
    vm.key('shift-tab')
    je('\n<p>text\n<b>tucne</b></p>\n', 'Shift+Tab odsazeni zrusi')
    vm.keys('ctrl-home', 'down', 'ctrl-d')
    je('\n<p>text\n<p>text\n', 'Ctrl+D zdvoji radek')
    vm.keys('ctrl-z', 'alt-up')
    je('\n<p>text\n<div>\n<b>', 'Alt+sipka posune radek')
    vm.keys('alt-down', 'ctrl-home', 'ctrl-l')
    vm.wait('Hledaný text')
    vm.type('text\n')
    vm.wait('Nahradit za')
    vm.type('obsah\n')
    vm.wait('Nahradit označený')
    vm.keys('v')
    vm.wait('Nahrazeno: 1')
    vm.key('ret')
    je('<p>obsah', 'najit a nahradit')
    vm.key('ctrl-g')
    vm.wait('Číslo řádku')
    vm.type('4\n')
    vm.wait('Řádek 4/')
    vm.key('f9')                                     # ulozi a pusti server
    s = vm.wait('Otevřete v prohlížeči')
    check(f'http://localhost:{PORT["pomucky"]}/ZK.HTM' in s, 'F9 ukaze adresu nahledu', s)
    vm.shot('39-nahled')
    st, b, _ = ziskej('/ZK.HTM', cast='pomucky')
    check(st == 200 and b'<p>obsah' in b and b'__kalash/zmeny' in b, 'nahled bezi i s obnovovanim', b)
    vm.key('ret')
    stare = cislo('pomucky')
    vm.type('<i>novinka</i>')
    vm.key('f2')
    vm.wait('ULOŽENO')
    check(zmena(stare, cast='pomucky') and 'novinka' in ziskej('/ZK.HTM', cast='pomucky')[1].decode(), 'po F2 se stranka obnovi')
    vm.key('ctrl-n')
    vm.type('zk.css')
    vm.key('ctrl-o')
    vm.wait('Vytvořit')
    vm.key('ret')
    vm.wait('2 ZK.CSS')
    vm.type('.a {\nm10-20')
    vm.key('tab')
    vm.type('\ncolor red;\n}\n')
    je('\nmargin: 10px 20px;\n', 'zkratka v CSS')
    vm.key('ctrl-b')
    vm.wait('chybí dvojtečka')
    vm.keys('ret', 'ctrl-w', 'right', 'ret')
    vm.wait('<div>')
    vm.key('ctrl-n')
    vm.type('zk.ks')
    vm.key('ctrl-o')
    vm.wait('Vytvořit')
    vm.key('ret')
    vm.wait('2 ZK.KS')
    vm.type('if 1 {\nprint(1)\n}\nprnt(2)\n')
    vm.key('ctrl-b')
    s = vm.wait('Neznámá funkce prnt')
    check('Řádek 4:' in s, 'kontrola KalashScriptu', s)
    vm.keys('ret', 'ctrl-p')
    je('\nif 1 {\n    print(1)\n}\n', 'zformatovani KalashScriptu')
    vm.keys('f10', 'right', 'ret')
    vm.wait('PŘIPRAVEN')


def vypni(vm, img, cekat=1.7):
    """Tvrde vypnuti, jako kdyz se zavre okno QEMU; disk musi zustat v poradku."""
    time.sleep(cekat)                               # relace se uklada po vterine bez psani
    def zapisy(): return sum(d['stats']['wr_operations'] + d['stats']['flush_operations'] for d in vm.qmp('query-blockstats'))
    klid, n = time.time(), zapisy()
    while time.time() - klid < .7:                  # na pretizenem pocitaci uklada dele; vypina se az po ulozeni
        time.sleep(.1)
        if zapisy() != n:
            klid, n = time.time(), zapisy()
    vm.quit()
    r = subprocess.run(['fsck.fat', '-n', img], capture_output=True, text=True)
    check(r.returncode == 0, 'fsck.fat po tvrdem vypnuti', r.stdout)


def relace(vm):
    """F6 po startu obnovi, co bylo otevrene."""
    vm.key('f6')
    vm.wait('Není co obnovit')
    vm.key('ret')
    vm.key('f12')
    vm.type('cd skripty\necho prvni\n')


def relace_po(img, tmp, **druhe):
    """druhe = jina obrazovka pri obnove (pro rezim 80x25)."""
    dalsi = lambda **kw: boot(img, tmp, **kw)
    text, panel, pane = (lambda i: lambda: okna(vm)[i])(0), (lambda i: lambda: okna(vm)[i])(1), (lambda i: lambda: okna(vm)[i])(2)
    vm = dalsi()
    s = vm.wait('F6 obnoví relaci z')
    check('Obnovit relaci' in s and '18:58' in s and 'editor' not in s, 'po startu se relace nabidne', s)
    vm.key('f6')
    s = vm.wait('\nprvni')
    check('C:\\SKRIPTY>' in s and 'F6 obnoví' not in s, 'EXIT ulozi terminal i slozku', s)
    vm.type('dir > \\smaz.txt\n')
    vm.type('serve \\web\n')
    vm.wait('Zveřejněno', 60)
    vm.type('kc\n')
    vm.wait('Kalash Commander')
    vm.type('p')
    vm.key('f4')
    vm.wait('1 PISKVOR.KS')
    vm.keys(*['down'] * 5)
    for jmeno in ('\\smaz.txt', 'ahoj.ks'):
        vm.key('ctrl-n')
        vm.type(jmeno)
        vm.key('ctrl-o')
        vm.wait(jmeno.strip('\\').upper())
        cekej(lambda: jmeno not in text(), 'otevreni')
    vm.type('# neulozeno ')
    vm.key('ctrl-n')
    vm.type('novy text\nbez jmena')
    vm.key('f7')
    vm.wait('F7Zavřít')
    vm.type('echo dole\nech')
    vm.wait('>ech')
    vm.key('ctrl-t')
    vm.wait('(červený)')
    vm.keys('down', 'ret')
    vm.wait('Jméno záložky')
    vm.key('ret')
    vm.wait('2 KScript 2')
    vm.type('func dva(n) {\nif n < 0 { return "}" }\nreturn n * 2\n}\nx = [-7, "dva \\"\\n", {a: {b: [1]}}, null, 2147483647]\n')
    vm.wait('2147483647]')
    vm.key('f8')
    vm.wait('CSS Docs')
    vm.keys('c', 'ret', 'down', 'down', 'down')
    cekej(lambda: 'Prvek s id=' in panel(), 'dokumentace')
    time.sleep(.3)                                  # az se dokresli
    pred = vm.screen().split('\n')[2:]
    vypni(vm, img)

    # neco maleho po startu nesmi rozdelanou praci prepsat
    mt('mdel', '-i', img, '::/SMAZ.TXT')
    vm = dalsi()
    vm.wait('editor (souborů: 4), Commander')
    vm.type('ver\n')
    vypni(vm, img)

    if druhe:                                       # obnova v jinem rozliseni a zpet
        vm = dalsi(**druhe)
        vm.key('f6')
        vm.wait('SMAZ.TXT')
        vm.key('ret')
        vm.wait('CSS Docs')
        s = vm.wait('F7 = terminál')
        check('novy text' in text() and 'KScript 2' in s and 'dva \\"\\n' in pane(), 'obnova v jinem rozliseni', s)
        vm.shot('44-relace-jina')
        vypni(vm, img)
    vm = dalsi()
    vm.shot('45-relace-nabidka' if not druhe else '46-relace-nabidka-text')
    vm.key('f6')
    if not druhe:
        s = vm.wait('nejdou otevřít')
        check('C:\\SMAZ.TXT' in s, 'smazany soubor se ohlasi', s)
        vm.key('ret')
    vm.wait('CSS Docs')
    vm.wait('F7 = terminál')
    time.sleep(.3)
    ted = vm.screen().split('\n')[2:]
    bez = lambda r: re.sub(r'[═ ]+', ' ', re.sub(r'\d \*?\S+\.(TXT|KS)|\d \*Nový|CSS Docs', '', r))
    if not druhe:
        check([bez(r) for r in ted] == [bez(r) for r in pred], 'obrazovka je stejna jako pred vypnutim', '\n'.join(pred + ted))
        vm.shot('47-relace')
    check('*Nový' in vm.screen() and 'SMAZ' not in vm.screen() and '#jmeno' in panel().split('─')[-1], 'zalozky a vybrane heslo', vm.screen())
    vm.keys('alt-t')                               # menu -> editor
    vm.wait('VKLÁDÁNÍ')
    vm.type('!')
    cekej(lambda: '\nbez jmena!\n' in text(), 'neulozeny text i s kurzorem')
    vm.keys('ctrl-2')
    cekej(lambda: '# neulozeno # Uk' in text(), 'neulozena zmena')
    check('*AHOJ.KS' in vm.screen(), 'neulozene zmeny jsou zpet a porad neulozene', vm.screen())
    vm.key('ctrl-1')
    cekej(lambda: 'iškvor' in text(), 'soubor z disku')
    vm.wait('Řádek 6/')
    check(True, 'kurzor je na svem miste')
    vm.key('f7')
    vm.wait('F7Zavřít')
    vm.type('cls\ndva(21)\nx\n')
    cekej(lambda: '\n42\n' in pane() and '{a: {b: [1]}}' in pane() and '2147483647]\n' in pane(), 'KalashScript: ' + pane())
    check(True, 'promenne a funkce KalashScriptu')
    vm.key('ctrl-1')
    vm.type('o znovu\n')
    cekej(lambda: ('\nznovu\n' in pane()) or (druhe and '\nC:\\SKRIPTY>o znovu' in pane()), 'rozepsany prikaz')
    check('\ndole\n' in pane(), 'obsah terminalu a rozepsany prikaz', pane())
    vm.keys('esc', 'f10')
    for _ in range(2):
        vm.wait('Neuložené změny')
        vm.keys('right', 'ret')
        time.sleep(.3)
    s = vm.wait('Kalash Commander')
    check('PISKVOR.KS' in s, 'pod editorem je Commander', s)
    vm.key('esc')
    vm.wait('PŘIPRAVEN')
    check('Zveřejněno:     C:\\WEB' in vm.cmd('serve', 'Zveřejněno'), 'HTTP server zase bezi', vm.screen())
    vm.keys('up', 'up')
    vm.wait('>cls')
    vm.keys('up', 'up', 'up')                        # historie prikazu z minula
    cekej(lambda: re.search(r'>\w', vm.screen()), 'historie')
    vm.key('esc')
    vm.type('sysmon\n')
    vm.wait('Poslední události')
    vypni(vm, img, .8)
    vm = dalsi()
    vm.key('f6')
    vm.wait('Poslední události')
    check(True, 'SYSMON se otevre znovu')
    vm.key('esc')
    vm.wait('PŘIPRAVEN')
    vypni(vm, img, 2)

    soubor = [x for x in mt('mdir', '-b', '-i', img, '::/SYSTEM/RELACE').decode().split() if x.endswith('.SES')]
    check(len(soubor) == 1, 'jeden soubor relace', soubor)
    data = bytearray(mt('mcopy', '-i', img, soubor[0], '-'))
    data[len(data) // 2] ^= 0x55
    zapis(img, tmp, soubor[0][2:], bytes(data))
    vm = dalsi()
    vm.key('f6')
    vm.wait('poškozený')
    vm.key('ret')
    check('KalashOS' in vm.cmd('ver', 'verze'), 'poskozena relace nevadi')
    return vm


def relace_text(vm):
    relace(vm)


def relace_text_po(img, tmp):
    return relace_po(img, tmp, vga='cirrus')


def relace_ucty(vm):
    """Kazdy uzivatel ma svou relaci."""
    vm.key('f12')
    for jmeno in ('pavel', 'eva'):
        vm.type(f'user add {jmeno}\n')
        if jmeno == 'eva':
            vm.wait('současné heslo (PAVEL)')
            vm.type('Tajne123\n')
            vm.wait('Práva účtu')
            vm.key('ret')
        vm.wait('Nové heslo pro ' + jmeno.upper())
        vm.type('Tajne123\n')
        vm.wait('Heslo znovu')
        vm.type('Tajne123\n')
        vm.wait('Účet vytvořen')
        vm.type('cls\n')


def relace_ucty_po(img, tmp):
    for krok, kdo in enumerate(('pavel', 'eva', 'pavel')):
        vm = VM(img, tmp)
        vm.wait('Přihlaste se', 60)
        check('relac' not in vm.screen(), 'pred prihlasenim se nic nenabizi')
        vm.key('f12')
        vm.type(f'{kdo}\nTajne123\n')
        vm.wait('PŘIPRAVEN')
        s = vm.screen()
        if kdo == 'eva':
            check('F6 obnoví' not in s, 'cizi relace se nenabizi', s)
            vm.key('f6')
            vm.wait('Není co obnovit')
            vm.key('ret')
            vm.type('echo eva\n')
            vypni(vm, img)
            continue
        vm.wait('F6 obnoví')
        vm.key('f6')
        cekej(lambda: 'F6 obnoví' not in vm.screen(), 'obnoveni')
        if krok:
            break
        vm.type('edit\n')
        vm.wait('VKLÁDÁNÍ')
        vm.type('text od Pavla')
        time.sleep(1.7)
        vm.key('f5')
        vm.wait('Název souboru')
        vm.type('NEULOZIT')
        vypni(vm, img)                               # s otevrenym dialogem plati posledni stav pred nim
    vm.wait('text od Pavla')
    vm.wait('VKLÁDÁNÍ')
    check('*Nový' in vm.screen(), 'vlastni relace po cizim prihlaseni', vm.screen())
    vm.keys('f10')
    vm.wait('Neuložené změny')
    vm.keys('right', 'ret')
    vm.wait('PŘIPRAVEN')
    vm.type('user del eva\n')
    vm.wait('Opravdu')
    vm.key('ret')
    vm.wait('současné heslo')
    vm.type('Tajne123\n')
    vm.wait('Účet smazán')
    vm.type('cls\n')
    check('1 soubor' in vm.cmd('dir \\system\\relace\\*.ses', 'soubor'), 'relace smazaneho uctu zmizela', vm.screen())
    return vm


def dalsi_disky(tmp):
    """Disk s oddilem FAT32 a logickym FAT16 a flashka FAT32 bez oddilu."""
    a, b = os.path.join(tmp, 'd1.img'), os.path.join(tmp, 'd2.img')
    subprocess.run(['truncate', '-s', '400M', a], check=True)
    subprocess.run(['truncate', '-s', '100M', b], check=True)
    subprocess.run(['sfdisk', '-q', a], input='label: dos\nstart=2048, size=300M, type=c\ntype=5\nsize=60M, type=6\n', text=True, check=True)
    casti = [int(x.split('start=')[1].split(',')[0]) for x in subprocess.run(['sfdisk', '-d', a], capture_output=True, text=True, check=True).stdout.splitlines() if 'start=' in x]
    mista = []
    for img, lba, mb, arg in ((a, casti[0], 300, ['-F32', '-s1', '-n', 'DATA']), (a, casti[2], 60, ['-F16', '-n', 'STARY']), (b, 0, 100, ['-F32', '-s2', '-n', 'FLASHKA'])):
        p = os.path.join(tmp, 'oddil')
        if os.path.exists(p):
            os.unlink(p)
        subprocess.run(['truncate', '-s', f'{mb}M', p], check=True)
        subprocess.run(['mkfs.fat', *arg, p], check=True, stdout=subprocess.DEVNULL)
        subprocess.run(['dd', f'if={p}', f'of={img}', 'bs=1M', f'oflag=seek_bytes', f'seek={lba * 512}', 'conv=notrunc,sparse', 'status=none'], check=True)
        mista.append((img, lba, mb))
    return a, b, mista


def jednotky(vm0):
    with tempfile.TemporaryDirectory() as tmp:
        img = os.path.join(tmp, 'c.img')
        subprocess.run(['sh', HERE + '/mkimg.sh', BOOT, KERNEL, img], check=True, stdout=subprocess.DEVNULL)
        a, b, mista = dalsi_disky(tmp)
        velky = hashlib.sha256(b'v').digest() * 200000
        with open(tmp + '/velky.bin', 'wb') as f:
            f.write(velky)
        with open(tmp + '/Dlouhe jmeno souboru.txt', 'w') as f:
            f.write('z windows\n')
        mt('mcopy', '-i', b, tmp + '/velky.bin', tmp + '/Dlouhe jmeno souboru.txt', '::/')
        vm = boot(img, tmp, extra=('-drive', f'file={a},format=raw,if=ide,index=1', '-drive', f'file={b},format=raw,if=none,id=v', '-device', 'virtio-blk-pci,drive=v'))
        try:
            vm.key('f12')
            s = vm.cmd('vol')
            check(all(x in s for x in ('jednotce D je DATA', 'jednotce E je STARY', 'jednotce F je FLASHKA', 'FAT32', 'FAT16')), 'VOL: jednotky na dalsich discich', s)
            vm.shot('40-vol')
            check('jednotka tu není' in vm.cmd('x:'), 'neexistujici jednotka')
            check('D:\\>' in vm.cmd('d:'), 'prepnuti na D:')
            vm.cmd('md prace')
            vm.cmd('cd prace')
            vm.cmd('echo na decku > a.txt')
            check('Výpis adresáře D:\\PRACE' in vm.cmd('dir'), 'DIR na D:', vm.screen())
            check('D:\\>' in vm.cmd('cd \\'), 'CD \\ zustane na D:', vm.screen())
            check('\nna decku' in vm.cmd('type \\prace\\a.txt'), 'cesta od korene plati pro aktualni jednotku', vm.screen())
            check('C:\\>' in vm.cmd('c:') and 'D:\\PRACE>' in vm.cmd('cd d:\\prace'), 'CD mezi jednotkami')
            check('C:\\>' in vm.cmd('c:') and 'D:\\PRACE>' in vm.cmd('d:'), 'jednotka si pamatuje slozku')
            vm.cmd('c:')
            vm.type('copy f:\\velky.bin d:\\\n')
            vm.wait('1 soubor', 60)
            vm.cmd('xcopy c:\\skripty d:\\skr', 'Zkopírováno do D:\\SKR')
            vm.cmd('xcopy c:\\skripty e:\\skr', 'Zkopírováno do E:\\SKR')
            check('1 soubor' in vm.cmd('move d:\\prace\\a.txt f:\\b.txt', 'soubor'), 'MOVE mezi disky')
            check('\nz windows' in vm.cmd('type f:\\dlouhe~1.txt'), 'soubor s dlouhym jmenem')
            vm.type('copy con s.ks\n')
            vm.wait('Ctrl+Z')
            vm.type('for i = 1 to 150 { write("D:\\\\F" + i + ".TXT", "cislo " + i) }\nfor i = 1 to 150 step 2 { remove("D:\\\\F" + i + ".TXT") }\nprint("hotovo", len(files("D:\\\\F*.TXT")))\n')
            vm.key('ctrl-z')
            t = time.time()
            vm.type('cls\ns\n')
            s = vm.wait('hotovo', 120)
            check('hotovo 75' in s, f'koren FAT32 roste ({time.time() - t:.0f} s na 225 zmen)', s)
            vm.type('edit d:\\prace\\novy.txt\n')
            s = vm.wait('VKLÁDÁNÍ')
            vm.type('z editoru')
            vm.key('f2')
            vm.wait('ULOŽENO')
            vm.key('f10')
            vm.wait('PŘIPRAVEN')
            vm.type('kc\n')
            vm.wait('Kalash Commander')
            vm.key('f11')
            s = vm.wait('Jednotka')
            check('D:  DATA' in s and 'F:  FLASHKA' in s, 'Commander: vyber jednotky', s)
            vm.shot('41-jednotka')
            vm.keys('down', 'ret')
            vm.wait(' D:\\ ')
            vm.wait('F100.TXT')
            vm.shot('42-kc')
            vm.key('esc')
            vm.wait('PŘIPRAVEN')
            vm.cmd('deltree d:\\skr', 'A/N')
            vm.type('a')
            check('SKR' not in vm.cmd('dir d:\\', 'volných'), 'DELTREE na D:')
            check('odepřen' not in vm.cmd('rd d:\\', 'Chyba'), 'koren smazat nejde')
            s = vm.cmd('disks')
            check('D: DATA' in s and 'E: STARY' in s, 'DISKS ukaze pismena', s)
            vm.type('exit\n')
            check(vm.p.wait(timeout=15) == 0, 'jednotky: vypnuti')
        finally:
            if vm.p.poll() is None:
                vm.shot('chyba-jednotky')
                vm.p.kill()
                vm.p.wait()
        for i, (f, lba, mb) in enumerate(mista):
            p = os.path.join(tmp, 'zpet')
            subprocess.run(['dd', f'if={f}', f'of={p}', 'bs=1M', 'iflag=skip_bytes,count_bytes', f'skip={lba * 512}', f'count={mb << 20}', 'status=none'], check=True)
            r = subprocess.run(['fsck.fat', '-n', '-v', p], capture_output=True, text=True)
            check(r.returncode == 0 and 'wrong' not in r.stdout, f'fsck.fat jednotky {"DEF"[i]}: bez chyb', r.stdout + r.stderr)
        at = f'{a}@@{mista[0][1] * 512}'
        check(mt('mcopy', '-i', at, '::/VELKY.BIN', '-') == velky, 'velky soubor se zkopiroval presne')
        check(mt('mcopy', '-i', at, '::/PRACE/NOVY.TXT', '-') == b'z editoru', 'soubor z editoru je na D:')
        check(mt('mcopy', '-i', at, '::/F100.TXT', '-') == b'cislo 100', 'soubory ze skriptu')
        check(b'na decku' in mt('mcopy', '-i', b, '::/B.TXT', '-'), 'presunuty soubor je na F:')


def prava(vm):
    vm.key('f12')
    for jmeno in ('pavel', 'eva'):
        vm.type(f'user add {jmeno}\n')
        if jmeno == 'eva':
            vm.wait('současné heslo (PAVEL)')
            vm.type('Tajne123\n')
            vm.wait('Práva účtu')
            vm.shot('43-role')
            vm.key('ret')
        vm.wait('Nové heslo pro ' + jmeno.upper())
        vm.type(jmeno + '123\n' if jmeno == 'eva' else 'Tajne123\n')
        vm.wait('Heslo znovu')
        vm.type(jmeno + '123\n' if jmeno == 'eva' else 'Tajne123\n')
        vm.wait('Účet vytvořen')
        vm.type('cls\n')
    s = vm.cmd('user')
    check(re.search('PAVEL +správce', s) and re.search('EVA +uživatel', s), 'USER ukaze prava', s)
    vm.type('user admin pavel /n\n')
    vm.wait('jediný správce')
    for c in ('md ucto', 'md ucto\\sklad', 'echo tajne > ucto\\a.txt', 'md cteni', 'echo verejne > cteni\\b.txt', 'md spolu', 'echo web > spolu\\w.txt',
              'perm ucto pavel rw', 'perm cteni * r', 'perm cteni eva r', 'perm spolu @ucetni rw', 'perm spolu eva rw'):
        vm.cmd(c)
    s = vm.cmd('perm')
    check('C:\\UCTO' in s and 'PAVEL' in s and '@UCETNI' in s and 'jen čtení' in s, 'PERM vypise pravidla', s)
    vm.shot('44-perm')
    check('změnit to nejde' in vm.cmd('perm \\system eva rw'), '\\SYSTEM je vzdy jen pro spravce')
    vm.type('lock\n')
    vm.wait('Stanice je uzamčena')
    vm.keys('up', *['backspace'] * 6)
    vm.type('eva\neva123\n')
    vm.wait('PŘIPRAVEN')
    vm.wait('EVA  C:')
    ne = 'nemáte oprávnění'
    for c in ('type \\system\\users.cfg', 'dir \\system', 'type ucto\\a.txt', 'dir ucto', 'echo x > ucto\\x.txt', 'echo x > cteni\\x.txt', 'del cteni\\b.txt',
              'ren cteni jinam', 'ren cteni\\b.txt c.txt', 'move cteni\\b.txt spolu', 'copy ucto\\a.txt spolu', 'echo zle >> autoexec.bat', 'del autoexec.bat',
              'rd cteni /s', 'attrib +r cteni\\b.txt', 'xcopy ucto spolu\\u', 'get http://10.0.2.2:1/ cteni\\g.txt'):
        vm.type('cls\n')
        vm.wait('PŘIPRAVEN')
        vm.type(c + '\n')
        if c.startswith('rd'):
            vm.wait('A/N')
            vm.type('a')
        vm.wait(ne)
        vm.wait('PŘIPRAVEN')
    check(True, 'uzivatel nesmi do cizich slozek, k systemu ani menit AUTOEXEC.BAT')
    check('\nverejne' in vm.cmd('type cteni\\b.txt') and '\nweb' in vm.cmd('type spolu\\w.txt'), 'uzivatel smi, co mu pravidla dovoli', vm.screen())
    vm.cmd('echo jde to > spolu\\eva.txt')
    check('\njde to' in vm.cmd('type spolu\\eva.txt'), '... i zapis')
    vm.type('copy con spolu\\s.ks\n')
    vm.wait('Ctrl+Z')
    vm.type('try { print(read("\\\\SYSTEM\\\\USERS.CFG")) } catch e { print("A", e) }\ntry { write("\\\\UCTO\\\\A.TXT", "x") } catch e { print("B", e) }\nprint("C", exists("\\\\UCTO\\\\A.TXT"))\n')
    vm.key('ctrl-z')
    s = vm.cmd('spolu\\s', '\nC 0')
    check(s.count(ne) == 2, 'ani skript prava neobejde', s)
    for c in ('settings', 'user del pavel', 'install', 'date 01.01.2030', 'log /c', 'perm ucto eva rw', 'passwd pavel'):
        vm.type('cls\n' + c + '\n')
        vm.wait('Povolení správce')
        vm.key('esc')
        vm.wait('smí jen správce.')
        vm.wait('PŘIPRAVEN')
    check(True, 'prikazy spravce uzivatel nepusti')
    vm.type('settings\n')
    vm.wait('Povolení správce')
    vm.type('eva\neva123\n')
    vm.wait('není správce')
    vm.key('ret')
    vm.type('cls\nsettings\n')
    vm.wait('Povolení správce')
    vm.type('pavel\nTajne123\n')
    vm.wait('Nastavení systému')
    vm.key('esc')
    vm.wait('PŘIPRAVEN')
    check(ne in vm.cmd('type \\system\\users.cfg'), 'povoleni spravce plati jen pro jeden prikaz', vm.screen())
    vm.type('kc\n')
    vm.wait('Kalash Commander')
    vm.type('u')
    vm.key('ret')
    vm.wait(ne)
    vm.keys('ret', 'esc')
    vm.wait('PŘIPRAVEN')
    vm.type('passwd\n')
    vm.wait('současné heslo (EVA)')
    vm.keys('esc')
    vm.type('cls\nlock\n')
    vm.wait('Stanice je uzamčena')
    vm.keys('up', *['backspace'] * 6)
    vm.type('pavel\nTajne123\n')
    vm.wait('PAVEL  C:')
    s = vm.cmd('log')
    check('správce PAVEL povolil: SETTINGS' in s, 'povoleni je v protokolu', s)
    vm.cmd('perm ucto /d')
    check('UCTO' not in vm.cmd('perm'), 'zruseni pravidla')


def ukazatel(vm):
    """Kde je ukazatel mysi: znak s prohozenymi barvami proti stavu bez mysi."""
    ted = vm.raw()
    vm.keys('f12', 'f12')                           # klavesa ukazatel schova
    time.sleep(.15)
    bez = vm.raw()
    r = [(i // 2 % vm.w, i // 2 // vm.w) for i in range(1, len(ted), 2) if ted[i] != bez[i] and ted[i] == (bez[i] >> 4 | (bez[i] & 15) << 4)]
    return r


def mys(vm):
    vm.key('f12')
    check('mouse: virtuální (vmmouse), s kolečkem' in vm.cmd('dmesg', 'mouse'), 'mys nalezena', vm.screen())
    vm.cmd('md m')
    vm.type('copy con m\\t.txt\n')
    vm.wait('Ctrl+Z')
    vm.type(''.join(f'radek {i} alfa_{i} beta\n' for i in range(1, 91)))
    vm.key('ctrl-z')
    vm.wait('PŘIPRAVEN')
    vm.type('cls\n')
    vm.wait('PŘIPRAVEN')
    vm.mys(40, 20)
    check((40, 20) in ukazatel(vm), 'ukazatel je tam, kde mys hostitele')
    x, y = vm.najdi('F2')
    vm.mys(x + 3, y, 'klik')                        # napoveda dole funguje jako tlacitka
    vm.wait('Kalash Commander')
    vm.shot('46-mys-kc')
    x, y = vm.najdi('M       ')
    vm.mys(x + 1, y, 'klik')
    cekej(lambda: row(vm, vm.h - 2).split()[0] == 'M', 'KC: kliknuti vybere')
    vm.mys(x + 1, y, 'dvoj')
    vm.wait('T.TXT')
    x, y = vm.najdi('SKRIPTY')
    vm.mys(x, y, 'klik')
    check('SKRIPTY' in row(vm, vm.h - 2), 'KC: kliknuti prepne panel', row(vm, vm.h - 2))
    vm.mys(x, y, 'kolo+')
    check('SKRIPTY' not in row(vm, vm.h - 2), 'KC: kolecko')
    x, y = vm.najdi('T.TXT')
    vm.mys(x, y, 'klik')
    x, y = vm.najdi('F8Smaž')
    vm.mys(x, y, 'klik')
    vm.wait('Smazat soubor T.TXT?')
    x, y = vm.najdi('Ne  ')
    vm.mys(x, y, 'klik')
    time.sleep(.2)
    x, y = vm.najdi('T.TXT')
    vm.mys(x, y, 'dvoj')
    vm.wait('VKLÁDÁNÍ')

    x, y = vm.najdi('radek 5 ')
    vm.mys(x + 9, y, 'klik')
    check('Řádek 5/91  Sloupec 10' in row(vm, vm.h - 1), 'editor: kliknuti presune kurzor', row(vm, vm.h - 1))
    vm.mys(x + 9, y, 'dvoj')
    vm.type('X')
    check('radek 5 X beta' in vm.screen(), 'editor: dvojklik oznaci slovo', vm.screen())
    x, y = vm.najdi('radek 7 ')
    vm.mys(x, y, 'dolu')
    vm.mys(x + 3, y + 1)
    vm.mys(x + 5, y + 2, 'nahoru')
    vm.type('Y')
    check('\n║Y 9 alfa_9 beta' in '\n' + vm.screen(), 'editor: tazeni oznaci text', vm.screen())
    vm.mys(x + 5, y, 'kolo+', 'kolo+')
    check('radek 6 ' not in vm.screen() and 'radek 40 ' in vm.screen(), 'editor: kolecko posune text', vm.screen())
    vm.mys(x + 5, y, 'kolo-', 'kolo-', 'kolo-')
    check('radek 1 ' in vm.screen(), 'editor: a zpatky')
    x, y = vm.najdi('F8Menu')
    vm.mys(x, y, 'klik')
    x, y = vm.wait('Nový editor') and vm.najdi('Nový editor')
    vm.mys(x, y, 'klik')
    vm.wait('2 Nový')
    vm.shot('47-mys-editor')
    x, y = vm.najdi('*T.TXT')
    vm.mys(x, y, 'klik')
    check('/89' in row(vm, vm.h - 1), 'editor: zalozky', row(vm, vm.h - 1))
    x, y = vm.najdi('F7Terminál')
    vm.mys(x, y, 'klik')
    vm.wait('TERMINÁL')
    vm.type('dir')
    x, y = vm.najdi('radek 3 ')
    vm.mys(x, y, 'klik')
    vm.wait('VKLÁDÁNÍ')
    vm.type('Q')
    check('Qradek 3' in vm.screen(), 'z terminalu kliknutim do textu', vm.screen())
    vm.mys(20, vm.h - 5, 'klik')
    vm.wait('TERMINÁL')
    vm.keys('ret')
    vm.wait('Výpis adresáře')
    vm.mys(20, vm.h - 5)
    vm.mys(5, 5, 'klik')
    vm.keys('f10')
    vm.wait('Uložit před')
    x, y = vm.najdi('Ne  ')
    vm.mys(x, y, 'klik')
    vm.wait('Kalash Commander')
    vm.keys('esc')
    vm.wait('PŘIPRAVEN')
    vm.type('settings\n')
    vm.wait('Nastavení systému')
    x, y = vm.najdi('Síť')
    vm.mys(x, y, 'klik')
    vm.wait('DHCP')
    x, y = vm.najdi('Zabezpečení')
    vm.mys(x, y, 'klik')
    vm.wait('Pokusů')
    vm.mys(60, 3, 'klik')
    vm.mys(60, 3, 'klik')                           # vybrat a zmenit
    vm.key('esc')
    x, y = vm.najdi('F10Konec')
    vm.mys(x, y, 'klik')
    vm.wait('PŘIPRAVEN')
    for _ in range(3):
        vm.cmd('help')
    vm.mys(20, 20, 'kolo-')
    vm.wait('HISTORIE')
    vm.keys('esc')
    vm.type('cls\nout("p", mouse())\n'.replace('out("p", mouse())', 'copy con p.ks'))
    vm.wait('Ctrl+Z')
    vm.type('while not mouse().b { sleep(10) }\nm = mouse()\nprint("MYS", m.x, m.y)\n')
    vm.key('ctrl-z')
    vm.type('p\n')
    time.sleep(.5)
    vm.mys(33, 11, 'dolu', 'nahoru')
    vm.wait('MYS 33 10')

    # bez vmmouse posila mys jen posuny
    with tempfile.TemporaryDirectory() as tmp:
        img = os.path.join(tmp, 'c.img')
        subprocess.run(['sh', HERE + '/mkimg.sh', BOOT, KERNEL, img], check=True, stdout=subprocess.DEVNULL)
        v = boot(img, tmp, extra=('-machine', 'vmport=off'))
        try:
            v.key('f12')
            check('mouse: PS/2, s kolečkem' in v.cmd('dmesg', 'mouse'), 'mys PS/2')
            posun(v, -3000, -3000)
            posun(v, 81, 161)
            check((10, 10) in ukazatel(v), 'PS/2: ukazatel', ukazatel(v))
            posun(v, 3000, 3000)
            posun(v, -8 * (v.w - 1 - v.najdi('F2')[0]), 0)
            v.qmp('input-send-event', events=[{'type': 'btn', 'data': {'button': 'left', 'down': True}}])
            v.wait('Kalash Commander')
            v.type('w')
            cekej(lambda: 'WEB' in row(v, v.h - 2), 'klavesnice funguje dal')
        finally:
            v.p.kill()
            v.p.wait()


def posun(vm, dx, dy):
    while dx or dy:                                 # paket PS/2 unese nejvys 255 bodu
        a, b = max(-100, min(100, dx)), max(-100, min(100, dy))
        vm.qmp('input-send-event', events=[{'type': 'rel', 'data': {'axis': 'x', 'value': a}}, {'type': 'rel', 'data': {'axis': 'y', 'value': b}}])
        dx -= a
        dy -= b
        time.sleep(.015)
    time.sleep(.1)


def zvuk(vm0):
    """Tony z reproduktoru se nahraji do souboru a zmeri se jejich vyska."""
    with tempfile.TemporaryDirectory() as tmp:
        img, wav = os.path.join(tmp, 'c.img'), os.path.join(tmp, 'z.wav')
        subprocess.run(['sh', HERE + '/mkimg.sh', BOOT, KERNEL, img], check=True, stdout=subprocess.DEVNULL)
        zapis(img, tmp, '/T.KS', 'sound(440, 400)\nsound(0, 200)\nsound(1000, 400)\nwhile sound(0, 10) > 1 { sleep(20) }\nprint("DOHRANO")\n')
        zapis(img, tmp, '/U.KS', 'sound(3000, 9000)\nsleep(200)\nsound(0)\nprint("TICHO")\n')
        vm = boot(img, tmp, extra=('-audiodev', f'wav,id=s,path={wav}', '-machine', 'pcspk-audiodev=s'))
        try:
            vm.key('f12')
            vm.cmd('t', 'DOHRANO')
            vm.cmd('u', 'TICHO')
            time.sleep(1)
            vm.quit()
        finally:
            if vm.p.poll() is None:
                vm.p.kill()
                vm.p.wait()
        d = open(wav, 'rb').read()
        rate = int.from_bytes(d[24:28], 'little')
        v = memoryview(d[44:len(d) & ~3]).cast('h')[::2]
        tony, n = [], rate // 20
        for i in range(0, len(v) - n, n):               # po 50 ms spocitat, kolikrat signal prejde pres stred
            c = v[i:i + n]
            stred = (max(c) + min(c)) / 2
            tony.append(sum((a > stred) != (b > stred) for a, b in zip(c, c[1:])) * 10 if max(c) - min(c) > 2000 else 0)
        kolik = {hz: sum(abs(t - hz) <= 60 for t in tony) for hz in (440, 1000, 3000)}
        check(5 <= kolik[440] <= 10 and 5 <= kolik[1000] <= 10, 'tony maji spravnou vysku i delku', (kolik, tony))
        check(2 <= kolik[3000] <= 8, 'sound(0) ton utne', (kolik, tony))


RADIC = """
import sys, ldb
from samba.param import LoadParm
from samba.samdb import SamDB
from samba.auth import system_session
lp = LoadParm(); lp.load(sys.argv[1])
db = SamDB(session_info=system_session(), lp=lp)
def uprav(kdo, **k):
    m = ldb.Message(db.search(db.domain_dn(), expression='sAMAccountName=' + kdo, attrs=['cn'])[0].dn)
    for a, v in k.items():
        m[a] = ldb.MessageElement(v, ldb.FLAG_MOD_REPLACE, a)
    db.modify(m)
if sys.argv[2] == 'zaloz':
    for u, h in (('jnovak', 'Modra.Obloha1'), ('sef', 'Sefovo.Heslo1'), ('spravcova', 'Jine.Heslo99'), ('zakazany', 'Modra.Obloha1'), ('vyprsely', 'Modra.Obloha1'), ('mnoho', 'Modra.Obloha1')):
        db.newuser(u, h)
    uprav('dc1$', servicePrincipalName=['HOST/dc1', 'HOST/dc1.firma.test', 'ldap/dc1.firma.test', 'ldap/dc1.firma.test/firma.test'])    # jinak to dela sluzba dnsupdate
    uprav('jnovak', userPrincipalName='jan.novak@firma.cz')
    uprav('zakazany', userAccountControl='514')
    uprav('vyprsely', pwdLastSet='0')
    for g, kdo in (('\u00da\u010detn\u00ed', ['jnovak']), ('Vsichni', ['\u00da\u010detn\u00ed']), ('KalashOS-Admins', ['spravcova'])):
        db.newgroup(g)
        db.add_remove_group_members(g, kdo)
    db.add_remove_group_members('Domain Admins', ['sef'])
    for i in range(90):
        db.newgroup('Skupina%02d' % i)
        db.add_remove_group_members('Skupina%02d' % i, ['mnoho'])
elif sys.argv[2] == 'pocitac':
    for m in db.search(db.domain_dn(), expression='(&(objectClass=computer)(sAMAccountName=%s$))' % sys.argv[3]):
        print(m.dn, *(a + '=' + ','.join(sorted(map(str, m[a]))) for a in ('userAccountControl', 'dNSHostName', 'servicePrincipalName', 'msDS-SupportedEncryptionTypes', 'operatingSystem') if a in m))
else:
    uprav(sys.argv[3], userAccountControl=sys.argv[4])
"""


class Radic:
    """Radic domeny FIRMA.TEST (Samba) v oddelene siti; s okolim nemluvi. QEMU bezi ve stejne siti, adresa 10.0.2.2 je tenhle pocitac."""
    def __init__(self, tmp, sit=None):
        self.d, self.p = os.path.join(tmp, 'ad' + str(bool(sit))), None
        os.mkdir(self.d)
        self.sit = sit.sit if sit else subprocess.Popen(['unshare', '-n', 'sh', '-c', 'ip link set lo up; ip addr add 10.0.2.2/32 dev lo; echo; exec sleep 900'], stdout=subprocess.PIPE)
        if not sit:
            self.sit.stdout.readline()
        self.obal = ['nsenter', '-t', str(self.sit.pid), '-n']
        atexit.register(self.zavri)
        with open(self.d + '/ad.py', 'w') as f:
            f.write(RADIC)
        r = subprocess.run([*self.obal, 'samba-tool', 'domain', 'provision', '--targetdir=' + self.d, '--realm=FIRMA.TEST', '--domain=FIRMA', '--adminpass=Spravce.123', '--server-role=dc',
                            '--dns-backend=SAMBA_INTERNAL', '--host-name=dc1', '--host-ip=10.0.2.2', '--option=interfaces=lo', '--option=bind interfaces only=yes'], capture_output=True, text=True)
        check(r.returncode == 0, 'radic domeny zalozen', r.stdout[-1500:] + r.stderr[-1500:])
        self.conf = self.d + '/etc/smb.conf'
        s = open(self.conf).read().replace('[global]', f"""[global]
\tserver services = ldap, kdc, dns, winbindd, rpc, cldap
\tdcerpc endpoint servers = -winreg
\tpid directory = {self.d}
\tncalrpc dir = {self.d}/ncalrpc
\twinbindd socket directory = {self.d}/wb
\tntp signd socket directory = {self.d}/ntp""", 1)
        s = re.sub('log file = .*', f'log file = {self.d}/log', s)
        with open(self.conf, 'w') as f:
            f.write(s)
        self.py('zaloz')

    def py(self, *a):
        r = subprocess.run([*self.obal, 'python3', self.d + '/ad.py', self.conf, *a], capture_output=True, text=True)
        assert r.returncode == 0, r.stderr[-2000:]
        return r.stdout

    def start(self):
        self.p = subprocess.Popen([*self.obal, 'samba', '-i', '-M', 'single', '-s', self.conf], stdin=subprocess.PIPE, stdout=open(self.d + '/out', 'w'), stderr=subprocess.STDOUT, start_new_session=True)
        def zije():
            if self.p.poll() is not None:
                raise AssertionError('samba skoncila: ' + open(self.d + '/out').read()[-1500:])
            t = subprocess.run([*self.obal, 'ss', '-ltnH'], capture_output=True, text=True).stdout
            return all(f':{x} ' in t for x in (53, 88, 389))
        cekej(zije, 'radic domeny nebezi', 40)

    def stop(self):
        if self.p and self.p.poll() is None:
            os.killpg(self.p.pid, 9)
            self.p.wait()

    def zavri(self):
        self.stop()
        self.sit.kill()


def domena(vm0):
    """Active Directory: pripojeni, prihlaseni, skupiny, podvrzeny radic, vypadek site."""
    vm = None
    with tempfile.TemporaryDirectory(dir='/dev/shm') as tmp:            # zalozeni domeny ceka na tisice zapisu, v pameti je 7x rychlejsi
        ad = Radic(tmp)
        try:
            with ThreadPoolExecutor(2) as ex:
                zly = ex.submit(Radic, tmp, ad)
                ad.start()
                img = os.path.join(tmp, 'disk.img')
                subprocess.run(['sh', HERE + '/mkimg.sh', BOOT, KERNEL, img], check=True, stdout=subprocess.DEVNULL)
                mt('mmd', '-i', img, '::/SYSTEM')
                zapis(img, tmp, '/SYSTEM/SETTINGS.CFG', 'sit_rucne=1\nip=10.0.2.15\nmaska=255.255.255.0\nbrana=10.0.2.2\ndns=10.0.2.2\npokusy=20\n')
                zapis(img, tmp, '/SYSTEM/PRAVA.CFG', '\\UCTO|@ÚČETNÍ|RW\n\\VSE|@VSICHNI|R\n\\JEN|JNOVAK@FIRMA|RW\n\\JEN2|JNOVAK|RW\n')
                vm = domena1(ad, img, tmp)
                zly = zly.result()
            domena2(ad, zly, vm)
        finally:
            if vm and vm.p.poll() is None:
                vm.shot('chyba-domena')
                vm.p.kill()
                vm.p.wait()
            ad.zavri()


def heslo(vm, prikaz, h, ceka, okno='Heslo k doménovému účtu'):
    vm.type('cls\n')
    vm.wait('PŘIPRAVEN')
    vm.type(prikaz + '\n')
    vm.wait(okno)
    vm.type(h + '\n')
    s = vm.wait(ceka, 60)
    vm.wait('PŘIPRAVEN')
    return s


def do_domeny(vm, jmeno, h, ceka):
    """Na prihlasovaci obrazovce; pole se jmenem muze byt vyplnene."""
    vm.wait('Uživatel')
    vm.keys('up', 'end', *['backspace'] * 30)
    vm.type(jmeno + '\n' + h + '\n')
    return vm.wait(ceka, 60)


def domena1(ad, img, tmp):
    vm = boot(img, tmp, obal=ad.obal)
    vm.key('f12')
    s = vm.cmd('domain')
    check('není v žádné doméně' in s, 'DOMAIN bez domeny', s)
    s = vm.cmd('domain join firma.test')
    check('místního správce' in s, 'bez mistniho spravce se pripojit neda', s)
    vm.type('user add pavel\n')
    vm.wait('Nové heslo')
    vm.type('Tajne123\n')
    vm.wait('znovu')
    vm.type('Tajne123\n')
    vm.wait('Účet vytvořen')
    vm.cmd('md ucto')
    vm.cmd('md vse')
    vm.cmd('md jen')
    vm.cmd('md jen2')

    def join(jmeno, h, ceka, prikaz='domain join firma.test', prevzit=False):
        vm.type('cls\n' + prikaz + '\n')
        vm.wait('Jméno tohoto počítače')
        vm.keys(*['backspace'] * 15)
        vm.type('kalash1\n')
        vm.wait('Účet správce domény')
        vm.type(jmeno + '\n')
        vm.wait('Heslo k doménovému')
        vm.type(h + '\n')
        if prevzit:
            vm.wait('Převzít jeho účet?', 60)
            vm.key('ret')
        s = vm.wait(ceka, 60)
        vm.wait('PŘIPRAVEN')
        return s
    join('administrator', 'spatne', 'Nesprávné heslo.')
    join('nikdo', 'Spravce.123', 'Takový účet v doméně není.')
    join('administrator', 'Spravce.123', 'nejde najít', 'domain join jina.test')
    check('není v žádné' in vm.cmd('domain'), 'nepovedene pripojeni nic nezmeni', vm.screen())
    s = join('Administrator', 'Spravce.123', 'Hotovo.')
    check('firma.test (FIRMA)' in s, 'pripojeni do domeny', s)
    vm.shot('50-domena')
    s = ad.py('pocitac', 'KALASH1')
    check('CN=KALASH1,CN=Computers,DC=firma,DC=test' in s and 'userAccountControl=4096' in s and 'dNSHostName=kalash1.firma.test' in s and 'HOST/KALASH1,HOST/kalash1.firma.test' in s
          and 'EncryptionTypes=24' in s and 'KalashOS' in s, 'ucet pocitace v domene', s)
    s = vm.cmd('type \\system\\domain.cfg')
    s = heslo(vm, 'domain test jnovak', 'Modra.Obloha1', 'Skupiny')
    check('JNOVAK@FIRMA, uživatel' in s and 'Účetní' in s and 'Vsichni' in s and 'Domain Users' in s, 'overeni uctu a jeho skupin', s)
    s = heslo(vm, 'domain test jan.novak@firma.cz', 'Modra.Obloha1', 'Skupiny')
    check('JNOVAK@FIRMA, uživatel' in s and 'Účetní' in s, 'prihlasovaci jmeno ve tvaru e-mailu', s)
    s = heslo(vm, 'domain test FIRMA\\sef', 'Sefovo.Heslo1', 'Skupiny')
    check('SEF@FIRMA, správce' in s and 'Domain Admins' in s, 'spravce domeny je spravce', s)
    s = heslo(vm, 'domain test spravcova', 'Jine.Heslo99', 'Skupiny')
    check('SPRAVCOVA@FIRMA, uživatel' in s and 'KalashOS-Admins' in s, 'dalsi skupina zatim spravce nedela', s)
    s = vm.cmd('domain admins nenitu', 'není.')
    s = vm.cmd('domain admins kalashos-admins', 'členové skupiny')
    check('KalashOS-Admins' in s, 'skupina spravcu', s)
    s = heslo(vm, 'domain test spravcova', 'Jine.Heslo99', 'Skupiny')
    check('SPRAVCOVA@FIRMA, správce' in s, 'clen skupiny spravcu je spravce', s)
    s = heslo(vm, 'domain test mnoho', 'Modra.Obloha1', 'Skupiny')
    check(all('Skupina%02d' % i in s for i in range(90)), 'uzivatel v 90 skupinach', s)
    heslo(vm, 'domain test jnovak', 'spatne', 'Neplatné jméno nebo heslo')
    heslo(vm, 'domain test nikdo', 'spatne', 'Neplatné jméno nebo heslo')
    heslo(vm, 'domain test zakazany', 'Modra.Obloha1', 'zakázaný nebo zamčený')
    heslo(vm, 'domain test vyprsely', 'Modra.Obloha1', 'vypršelo')
    heslo(vm, 'domain test jnovak@jinde.cz', 'Modra.Obloha1', 'Neplatné jméno nebo heslo')
    check(True, 'spatne heslo, neznamy, zakazany, vyprsely a cizi ucet neprojdou')
    return vm


def domena2(ad, zly, vm):
    ne = 'Přístup odepřen'
    vm.type('cls\nlock\n')
    vm.wait('Stanice je uzamčena')
    check('Doména firma.test' in vm.screen(), 'prihlaseni ukazuje domenu')
    do_domeny(vm, 'jnovak', 'spatne', 'Neplatné jméno nebo heslo')
    time.sleep(1.2)
    do_domeny(vm, 'zakazany', 'Modra.Obloha1', 'zakázaný')
    vm.shot('51-domena-zakazany')
    vm.key('ret')
    do_domeny(vm, 'jnovak', 'Modra.Obloha1', 'JNOVAK@FIRMA  C:')
    vm.cmd('echo ano > ucto\\a.txt')
    check('\nano' in vm.cmd('type ucto\\a.txt'), 'skupina z domeny (s diakritikou) otevira slozku', vm.screen())
    check(ne in vm.cmd('echo ano > vse\\a.txt'), 'vnorena skupina smi jen cist', vm.screen())
    check('a.txt' not in vm.cmd('dir vse').lower() and ne not in vm.screen(), '... a cist smi', vm.screen())
    vm.cmd('echo ano > jen\\a.txt')
    check('\nano' in vm.cmd('type jen\\a.txt'), 'pravidlo pro domenove jmeno', vm.screen())
    check(ne in vm.cmd('dir jen2'), 'pravidlo pro mistni jmeno pro domenovy ucet neplati', vm.screen())
    check(ne in vm.cmd('type \\system\\domain.cfg') and ne in vm.cmd('type \\system\\domain.usr'), 'heslo pocitace uzivatel neprecte', vm.screen())
    s = vm.cmd('domain')
    check('JNOVAK@FIRMA, uživatel' in s and 'Účetní' in s, 'DOMAIN ukaze skupiny', s)
    s = vm.cmd('passwd')
    check('na počítači s Windows' in s, 'heslo se tu nemeni', s)
    vm.type('cls\nsettings\n')
    vm.wait('Povolení správce')
    vm.type('spravcova\nJine.Heslo99\n')
    vm.wait('Nastavení systému', 60)
    vm.key('esc')
    vm.wait('PŘIPRAVEN')
    check(True, 'prikaz povoli spravce z domeny')

    # radic zmizel: pusti se jen ten, kdo tu uz byl
    ad.stop()
    vm.type('cls\nlock\n')
    vm.wait('Stanice je uzamčena')
    do_domeny(vm, 'jnovak', 'spatne', 'Neplatné jméno nebo heslo')
    time.sleep(1.2)
    do_domeny(vm, 'nikdy', 'Modra.Obloha1', 'jen ten')
    vm.shot('52-domena-vypadek')
    vm.key('ret')
    do_domeny(vm, 'jan.novak@firma.cz', 'Modra.Obloha1', 'JNOVAK@FIRMA  C:')
    check('\nano' in vm.cmd('type ucto\\a.txt'), 'bez radice plati heslo a skupiny z posledniho prihlaseni', vm.screen())
    vm.type('cls\nlock\n')
    vm.wait('Stanice je uzamčena')

    # jiny server se vydava za radic a hesla vsech uctu zna
    zly.start()
    do_domeny(vm, 'sef', 'Sefovo.Heslo1', 'Účet tohoto počítače')
    vm.key('ret')
    check('Odemkněte stanici' in vm.screen(), 'podvrzeny radic nikoho dovnitr nepusti', vm.screen())
    zly.stop()

    ad.start()
    ad.py('ucet', 'jnovak', '514')
    do_domeny(vm, 'jnovak', 'Modra.Obloha1', 'zakázaný')
    vm.key('ret')
    check('Odemkněte stanici' in vm.screen(), 'zakazany ucet se s radicem na siti neprihlasi, i kdyz tu uz byl', vm.screen())
    do_domeny(vm, 'pavel', 'Tajne123', 'PAVEL  C:')
    check(True, 'mistni spravce se prihlasi vzdy')

    vm.type('cls\ndomain leave\n')
    vm.wait('Odpojit počítač?')
    vm.key('ret')
    vm.wait('zůstal, smazat')
    check('domain' not in vm.cmd('dir \\system').lower(), 'odpojeni smaze heslo pocitace i otisky hesel', vm.screen())
    vm.type('cls\ndomain join firma.test sef\n')
    vm.wait('Jméno tohoto počítače')
    vm.keys(*['backspace'] * 15)
    vm.type('kalash1\n')
    vm.wait('Heslo k doménovému')
    vm.type('Sefovo.Heslo1\n')
    vm.wait('Převzít jeho účet?', 60)
    vm.key('ret')
    vm.wait('Hotovo.', 60)
    vm.wait('PŘIPRAVEN')
    check(True, 'opetovne pripojeni prevezme ucet')
    vm.type('cls\ndomain leave sef\n')
    vm.wait('Odpojit počítač?')
    vm.key('ret')
    vm.wait('Heslo k doménovému')
    vm.type('Sefovo.Heslo1\n')
    vm.wait('už v doméně není', 60)
    check(not ad.py('pocitac', 'KALASH1'), 'odpojeni smaze i ucet pocitace')
    vm.wait('PŘIPRAVEN')
    vm.type('exit')
    try:
        vm.key('ret')
    except (OSError, ValueError):
        pass
    check(vm.p.wait(timeout=10) == 0, 'domena: EXIT vypne pocitac')


def volny_port():
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]


VELKY = hashlib.sha512(b'kalash').digest() * 20000      # 1,28 MB


def pridej_web(img, tmp):
    zapis(img, tmp, '/WEB/VELKY.PNG', VELKY)
    zapis(img, tmp, '/WEB/UTF.TXT', 'Žluťoučký kůň – „ahoj“'.encode())
    mt('mmd', '-i', img, '::/WEB/POD')
    zapis(img, tmp, '/WEB/POD/CAST.TXT', 'Příliš\n')


PORT = {}                                           # cast -> port jejiho serveru na PC


def presmerovani(cast):
    p = PORT[cast] = volny_port()
    return {'net': f'user,id=n0,hostfwd=tcp:127.0.0.1:{p}-:80',
            'extra': ('-fw_cfg', f'name=opt/kalash/host,string={p}:80:10.0.2.15')}


def ziskej(url, method='GET', body=None, cast='server'):
    c = http.client.HTTPConnection('127.0.0.1', PORT[cast], timeout=20)
    try:
        c.request(method, url, body)
        r = c.getresponse()
        return r.status, r.read(), r.headers
    finally:
        c.close()


def cislo(cast='server'):
    return ziskej('/__kalash/zmeny', cast=cast)[1]


def zmena(stare, timeout=5, cast='server'):
    end = time.time() + timeout
    while time.time() < end:
        if cislo(cast) != stare:
            return True
        time.sleep(.1)
    return False


def server(vm):
    WWW = PORT['server']
    vm.key('f12')
    s = vm.cmd('serve')
    check('Server neběží' in s, 'SERVE bez serveru', s)
    s = vm.cmd('serve \\web')
    check(f'http://localhost:{WWW}/' in s and 'http://10.0.2.15' in s and 'WWW' in s.split('\n')[0], 'SERVE slozka', s)
    st, b, h = ziskej('/')
    t = b.decode()
    check(st == 200 and 'Tahle stránka běží' in t and '__kalash/zmeny' in t and h['Content-Type'] == 'text/html; charset=utf-8'
          and int(h['Content-Length']) == len(b), 'stranka v UTF-8 se skriptem', t)
    check(cislo().decode() in t and '########' not in t, 'stranka zna sve cislo zmeny', t)
    st, b, h = ziskej('/style.css?v=1')
    check(st == 200 and h['Content-Type'].startswith('text/css') and b'<script' not in b and b'10203f' in b, 'CSS beze zmeny', b)
    check(ziskej('/app.js')[2]['Content-Type'].startswith('text/javascript'), 'typ JS')
    check(ziskej('/utf.txt')[1].decode() == 'Žluťoučký kůň – „ahoj“', 'soubor v UTF-8 zustane jak je')
    check(ziskej('/index.html')[0] == 200, '.html najde .HTM')
    t0 = time.time()
    with ThreadPoolExecutor(6) as ex:
        r = list(ex.map(lambda _: ziskej('/velky.png')[1] == VELKY, range(6)))
    check(all(r), f'6 soubeznych stazeni po 1,28 MB ({7680 / (time.time() - t0):.0f} KB/s)', r)
    st, b, h = ziskej('/', 'HEAD')
    check(st == 200 and not b and int(h['Content-Length']) > 500, 'HEAD')
    check(ziskej('/', 'POST', 'x=1')[0] == 405, 'POST odmitnut')
    st, b, h = ziskej('/pod')
    check(st == 301 and h['Location'] == '/pod/', 'slozka bez lomitka', h)
    vm.type('ren \\web\\pod\\cast.txt ')
    vm.keys('f12', '4', '8', 'f12')                  # čá na ceske klavesnici
    vm.type('st.txt\n')
    vm.wait('PŘIPRAVEN')
    st, b, h = ziskej('/pod/')
    check(st == 200 and 'ČÁST.TXT' in b.decode() and '%C4%8C%C3%81ST.TXT' in b.decode(), 'vypis slozky', b.decode())
    check(ziskej('/pod/%C4%8D%C3%A1st.txt')[1].decode() == 'Příliš\r\n', 'soubor s diakritikou v nazvu')
    check([ziskej(u)[0] for u in ('/nic.htm', '/../AUTOEXEC.BAT', '/%2e%2e/AUTOEXEC.BAT', '/..%5cAUTOEXEC.BAT', '/pod/../../README.TXT')] == [404, 403, 403, 400, 403],
          'ven ze slozky se nejde dostat', [ziskej(u)[0] for u in ('/nic.htm', '/../AUTOEXEC.BAT', '/%2e%2e/AUTOEXEC.BAT', '/..%5cAUTOEXEC.BAT', '/pod/../../README.TXT')])

    c = cislo()
    time.sleep(1)
    check(cislo() == c, 'bez zmeny se cislo nemeni')
    vm.cmd('echo b { color: red; } >> \\web\\style.css')
    check(zmena(c), 'zmena CSS se pozna')
    ziskej('/')
    c = cislo()
    vm.type('edit \\web\\index.htm\n')
    vm.wait('Uložit')
    vm.type('x')
    vm.key('f2')
    check(zmena(c), 'zmena stejneho souboru z editoru se pozna')
    check(ziskej('/')[1].startswith(b'x<!doctype'), 'server bezi i pri otevrenem editoru')
    vm.key('esc')
    vm.wait('PŘIPRAVEN')
    c = cislo()
    ziskej('/novy.htm')
    vm.cmd('echo ahoj > \\web\\novy.htm')
    check(zmena(c), 'chybejici stranka se obnovi, az soubor vznikne')

    socks = [socket.create_connection(('127.0.0.1', WWW)) for _ in range(20)]
    for k in socks:
        k.sendall(b'GET / HT')
    time.sleep(.5)
    for k in socks:
        k.close()
    for _ in range(20):
        try:
            st = ziskej('/app.js')[0]
            break
        except OSError:
            time.sleep(.5)
    check(st == 200, 'po 20 rozdelanych spojenich server dal odpovida')
    for junk in (b'\0\xff' * 3000, b'GET ' + b'/a' * 3000 + b' HTTP/1.1\r\n\r\n', b'GET\r\n\r\n', b'GET /%zz%00 HTTP/1.1\r\n\r\n'):
        with socket.create_connection(('127.0.0.1', WWW), timeout=5) as k:
            k.sendall(junk)
            k.shutdown(socket.SHUT_WR)
            try:
                k.recv(100)
            except OSError:
                pass
    check(ziskej('/app.js')[0] == 200, 'nesmyslne pozadavky server prezije')
    s = vm.cmd('serve')
    check('Poslední požadavky' in s and '404' in s, 'SERVE vypise stav', s)
    vm.shot('20-serve')

    vm.cmd('serve \\')
    check([ziskej(u)[0] for u in ('/SYSTEM/', '/system/events.log', '/system./events.log', '/%53YSTEM/EVENTS.LOG', '/README.TXT')] == [403] * 4 + [200], 'SYSTEM se neposila')
    check('SYSTEM' not in ziskej('/')[1].decode(), 'SYSTEM neni ve vypisu')
    check('nesmí' in vm.cmd('serve \\system'), 'SYSTEM nejde zverejnit')
    vm.cmd('serve \\web\\app.js')
    check(b'getElementById' in ziskej('/')[1] and ziskej('/style.css')[0] == 404, 'jeden soubor')
    s = vm.cmd('serve \\web 8000')
    check('z PC zatím ne' in s and ':8000/' in s, 'jiny port, nez jaky je presmerovany', s)
    check('Server zastaven' in vm.cmd('serve /stop'), 'SERVE /STOP')
    try:
        ziskej('/')
        ok = False
    except (OSError, http.client.HTTPException):
        ok = True
    check(ok, 'zastaveny server neodpovida')


def nahraj(url, data, heslo='Tajne123', prepsat=False, cast='nahravani'):
    c = http.client.HTTPConnection('127.0.0.1', PORT[cast], timeout=30)
    try:
        c.request('PUT', url, data, {'X-Heslo': heslo, **({'X-Prepsat': '1'} if prepsat else {})})
        r = c.getresponse()
        return r.status, r.read().decode()
    finally:
        c.close()


def nahravani(vm):
    ja = 'nahravani'
    vm.key('f12')
    vm.cmd('md \\web\\pod')
    vm.cmd('serve \\web')
    check(nahraj('/a.txt', b'x')[0] == 405 and b'type=file' not in ziskej('/pod/', cast=ja)[1] and ziskej('/__kalash/nahrat', cast=ja)[0] == 404, 'bez hesla se nahravat neda')
    vm.type('cls\nserve \\web /u\n')
    vm.wait('které bude prohlížeč chtít')
    vm.type('Tajne123\n')
    vm.wait('Server běží')
    for u, slozka in (('/__kalash/nahrat', "'/'"), ('/pod/', "'/pod/'")):
        t = ziskej(u, cast=ja)[1].decode()
        check('type=file' in t and 'Nahrát' in t and '########' not in t and slozka in t.replace('POD', 'pod'), 'formular na ' + u, t)
        with tempfile.NamedTemporaryFile('w', suffix='.js') as f:
            f.write(t.split('<script>')[1].split('</script>')[0])
            f.flush()
            if shutil.which('node'):
                r = subprocess.run(['node', '--check', f.name], capture_output=True, text=True)
                check(r.returncode == 0, 'skript formulare se prelozi', r.stderr)
    r = nahraj('/pod/M%C5%AFj%20soubor.txt', 'Příliš žluťoučký'.encode())
    check(r == (201, 'C:\\WEB\\POD\\MŮJSOUBO.TXT'), 'nahrani malého souboru', r)
    check(ziskej('/pod/m%C5%AFjsoubo.txt', cast=ja)[1].decode() == 'Příliš žluťoučký', '... a zase stazeni')
    t0 = time.time()
    r = nahraj('/velky.png', VELKY)
    check(r[0] == 201, f'nahrani 1,28 MB ({1280 / (time.time() - t0):.0f} KB/s)', r)
    check(ziskej('/velky.png', cast=ja)[1] == VELKY, 'velky soubor dorazil presne')
    check(nahraj('/prazdny.txt', b'')[0] == 201 and ziskej('/prazdny.txt', cast=ja)[1] == b'', 'prazdny soubor')
    r = nahraj('/velky.png', b'jiny')
    check(r[0] == 409 and 'existuje' in r[1], 'existujici soubor se bez zeptani neprepise', r)
    check(nahraj('/velky.png', b'jiny', prepsat=True)[0] == 201 and ziskej('/velky.png', cast=ja)[1] == b'jiny', 'prepsani')
    r = [nahraj(u, b'x', prepsat=True)[0] for u in ('/pod', '/', '/../x.txt', '/neni/x.txt', '/a%5cb.txt')]
    check(r == [403, 403, 403, 403, 400], 'kam nahrat nejde', r)
    with socket.create_connection(('127.0.0.1', PORT[ja])) as k:            # preruseny prenos
        k.sendall(b'PUT /pul.bin HTTP/1.1\r\nX-Heslo: Tajne123\r\nContent-Length: 500000\r\n\r\n' + b'x' * 200000)
        time.sleep(1)
        check(nahraj('/druhy.txt', b'x')[0] == 503, 'jedno nahravani naraz')
        k.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, b'\1\0\0\0\0\0\0\0')
    time.sleep(1)
    s = vm.cmd('dir \\web', 'volných')
    check('PUL' not in s and 'NAHRAVA' not in s, 'po prerusenem prenosu nic nezbude', s)
    with socket.create_connection(('127.0.0.1', PORT[ja]), timeout=10) as k:   # curl u velkych souboru ceka na 100 Continue
        k.sendall(b'PUT /cont.txt HTTP/1.1\r\nx-heslo: Tajne123\r\nExpect: 100-continue\r\ncontent-length: 4\r\n\r\n')
        check(b'100 Continue' in k.recv(100), '100 Continue')
        k.sendall(b'ahoj')
        check(b'201' in k.recv(1000), '... a pak telo')
    with socket.create_connection(('127.0.0.1', PORT[ja]), timeout=10) as k:
        k.sendall(b'PUT /moc.bin HTTP/1.1\r\nX-Heslo: Tajne123\r\nContent-Length: 150000000\r\n\r\n')
        check(b'507' in k.recv(1000), 'na soubor vetsi nez disk server nezacne cekat')
    vm.type('cls\nserve \\ /u\n')
    vm.wait('které bude prohlížeč chtít')
    vm.type('Tajne123\n')
    vm.wait('Server běží')
    r = [nahraj(u, b'zle', prepsat=True)[0] for u in ('/system/users.cfg', '/SYSTEM/x.txt', '/autoexec.bat', '/efi/x.efi', '/ok.txt')]
    check(r == [403] * 4 + [201], 'k systemu se nahrat neda', r)
    r = [nahraj('/zle.txt', VELKY if i == 1 else b'x', 'spatne')[0] for i in range(5)] + [nahraj('/zle.txt', b'x')[0]]
    check(r == [403] * 5 + [429], 'po peti spatnych heslech server chvili nenahrava', r)
    s = vm.cmd('log')
    check('nahráno C:\\OK.TXT z 10.0.2.2' in s and 'špatné heslo pro nahrání' in s, 'nahravani je v protokolu', s)
    vm.cmd('serve /stop')
    vm.type('settings\n')                             # heslo natrvalo
    vm.wait('Nastavení systému')
    vm.key('esc')
    vm.wait('PŘIPRAVEN')


def balicek(tmp, vystup, verze, klic, kernel=None, boot=None):
    subprocess.run(['sh', HERE + '/mkupd.sh', boot or BOOT, kernel or KERNEL, os.path.dirname(KERNEL) + '/data.pak', os.path.join(tmp, vystup)], check=True,
                   stdout=subprocess.DEVNULL, cwd=HERE + '/..', env={**os.environ, 'KALASH_KEY': klic, 'KALASH_VER': verze})


def aktualizace(vm0):
    """Podstrcene balicky neprojdou, spravny vymeni jen system; kdyz disk selze, vrati se puvodni."""
    vm = None
    with tempfile.TemporaryDirectory() as tmp:
        klice = [os.path.join(tmp, 'k1'), os.path.join(tmp, 'k2')]
        for k in klice:
            subprocess.run(['openssl', 'ecparam', '-name', 'prime256v1', '-genkey', '-noout', '-out', k], check=True)
        nas = bytes(int(x, 16) for x in re.findall('0x(..),', open(HERE + '/../kernel/updkey.inc').read()))
        muj = subprocess.run(['openssl', 'ec', '-in', klice[0], '-pubout', '-outform', 'DER'], check=True, capture_output=True).stdout[-65:]
        j = open(KERNEL, 'rb').read()
        check(j.count(nas) == 1, 'verejny klic je v jadre')
        j = j.replace(nas, muj)                         # soukromy klic k vydavani testy nemaji, proto si daji do jadra svuj
        ver = re.search('OS_VER *"(.*)"', open(HERE + '/../kernel/kernel.h').read())[1].encode()
        novy, kolik = re.subn(rb'(?<=[ /\0])' + re.escape(ver) + rb'(?=[\0 <\r])', b'9.9', j)
        check(2 < kolik < 20 and len(novy) == len(j), 'jadro s vyssi verzi', kolik)
        for n, d in (('stare.bin', j), ('nove.bin', novy)):
            with open(os.path.join(tmp, n), 'wb') as f:
                f.write(d)
        stare, nove = os.path.join(tmp, 'stare.bin'), os.path.join(tmp, 'nove.bin')
        for n in ('data.pak', 'mbr.bin', 'bootx64.efi'):
            shutil.copy(os.path.join(os.path.dirname(KERNEL), n), tmp)
        balicek(tmp, 'dobry.upd', '9.9', klice[0], nove)
        balicek(tmp, 'cizi.upd', '9.9', klice[1], nove)
        balicek(tmp, 'starsi.upd', '3.12', klice[0], stare)
        balicek(tmp, 'stejny.upd', ver.decode(), klice[0], stare)
        d = open(tmp + '/dobry.upd', 'rb').read()
        for n, x in (('zmeneny', d[:200000] + bytes([d[200000] ^ 1]) + d[200001:]), ('verze', d[:8] + b'9.8' + d[11:]), ('kratky', d[:-3000]), ('nic', b'<html>404</html>' * 99),
                     ('nulovy', d[:-80] + bytes(80)), ('nesmysl', d[:-80] + b'\x08\x30\x06\x02\x01\0\x02\x01\0' + bytes(71)), ('moc', d + bytes(900000))):
            with open(f'{tmp}/{n}.upd', 'wb') as f:
                f.write(x)

        class H(http.server.SimpleHTTPRequestHandler):
            def __init__(self, *a):
                super().__init__(*a, directory=tmp)

            def log_message(self, *a):
                pass

        srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), H)
        threading.Thread(target=srv.serve_forever, daemon=True).start()
        adr = f'http://10.0.2.2:{srv.server_port}/'
        img, usb = os.path.join(tmp, 'c.img'), os.path.join(tmp, 'usb.img')
        subprocess.run(['sh', HERE + '/mkimg.sh', BOOT, stare, img], check=True, stdout=subprocess.DEVNULL)
        subprocess.run(['sh', HERE + '/mkusb.sh', BOOT, tmp + '/mbr.bin', stare, usb], check=True, stdout=subprocess.DEVNULL)
        with open(usb, 'r+b') as f:                     # z instalacniho media udelat nainstalovany disk
            f.seek(2048 * 512 + 500)
            f.write(b'\0')
        mt('mcopy', '-i', usb + '@@1M', tmp + '/dobry.upd', '::/')
        try:
            vm = boot(img, tmp)
            vm.key('f12')
            for n, ceka in (('cizi', 'nemá platný podpis'), ('zmeneny', 'nemá platný podpis'), ('verze', 'nemá platný podpis'), ('nulovy', 'nemá platný podpis'), ('nesmysl', 'nemá platný podpis'),
                            ('kratky', 'je poškozený'), ('nic', 'To není balíček'), ('moc', 'moc velký'), ('starsi', 'je starší (3.12)'), ('stejny', 'Máte nejnovější'), ('neni', 'chybu 404')):
                s = vm.cmd(f'update {adr}{n}.upd', ceka)
                check('Aktualizovat' not in s, f'UPDATE: {n} se nenainstaluje', s)
            vm.cmd('echo moje > moje.txt')
            vm.type(f'cls\nupdate {adr}dobry.upd\n')
            vm.wait('Je tu verze 9.9')
            vm.shot('45-update')
            vm.key('esc')
            vm.wait('Nic se nezměnilo')
            vm.type(f'cls\nupdate {adr}dobry.upd\n')
            vm.wait('Je tu verze 9.9')
            vm.key('ret')
            check(vm.p.wait(timeout=60) == 0, 'po aktualizaci restart')
            vm = boot(img, tmp)
            vm.key('f12')
            check('verze 9.9' in vm.cmd('ver'), 'nabehla nova verze', vm.screen())
            check('\nmoje' in vm.cmd('type moje.txt'), 'soubory zustaly')
            check('Máte nejnovější' in vm.cmd(f'update {adr}dobry.upd', 'nejnovější'), 'podruhe uz neni co delat')
            s = vm.cmd('log')
            check(f'aktualizace z verze {ver.decode()} na 9.9' in s, 'aktualizace je v protokolu', s)
            vm.type('exit\n')
            check(vm.p.wait(timeout=15) == 0, 'vypnuti')
            r = subprocess.run(['fsck.fat', '-n', img], capture_output=True, text=True)
            check(r.returncode == 0, 'aktualizace: fsck.fat bez chyb', r.stdout + r.stderr)

            # nainstalovany disk s oddilem; prvni zapis do pulky jadra selze
            sektor = 2048 + 8 + 300
            for chyby, ceka in (([True] * 2, 'Vrátila se původní verze'), ([False], 'zazálohujte')):      # disk se vzpamatuje / nevzpamatuje
                vm = boot(usb, tmp, disk=('-blockdev', json.dumps({'driver': 'raw', 'node-name': 'd', 'file': {'driver': 'blkdebug', 'image': {'driver': 'file', 'filename': usb},
                          'inject-error': [{'event': 'pwritev', 'iotype': 'write', 'errno': 5, 'sector': sektor, 'once': x} for x in chyby]}}), '-device', 'ide-hd,drive=d,werror=report'))
                vm.key('f12')
                vm.type('update dobry.upd\n')
                vm.wait('Je tu verze 9.9')
                vm.key('ret')
                s = vm.wait('se nepodařilo zapsat', 60)
                check(ceka in s, 'vadny disk: ' + ceka, s)
                vm.key('ret')
                vm.wait('PŘIPRAVEN')
                check('DOBRY' in vm.cmd('dir dobry.upd', 'volných'), '... a system bezi dal i po chybe disku')
                vm.p.kill()
                vm.p.wait()
                vm = boot(usb, tmp)
                vm.key('f12')
                check(f'verze {ver.decode()}' in vm.cmd('ver'), 'puvodni verze po nepovedenem zapisu nastartuje', vm.screen())
                if chyby[0]:
                    vm.p.kill()
                    vm.p.wait()
            vm.type('update dobry.upd\n')
            vm.wait('Je tu verze 9.9')
            vm.key('ret')
            check(vm.p.wait(timeout=60) == 0, 'disk s oddilem: aktualizace ze souboru')
            vm = boot(usb, tmp)
            vm.key('f12')
            check('verze 9.9' in vm.cmd('ver'), 'disk s oddilem: nabehla nova verze', vm.screen())
        finally:
            srv.shutdown()
            if vm and vm.p.poll() is None:
                vm.shot('chyba-aktualizace')
                vm.p.kill()
                vm.p.wait()


def nastaveni(vm):
    vm.key('f12')
    s = vm.cmd('dmesg')
    check('spouštím terminál' in s and '[  OK  ] Síť je připravena' in s, 'DMESG', s)
    vm.type('settings\n')
    s = vm.wait('1024 x 768')
    check('Nastavení systému' in s and 'NEULOŽENO' not in s, 'SETTINGS', s)
    vm.keys('ret', 'ret')
    vm.wait('Vlastní...')
    vm.shot('21-rozliseni')
    vm.keys('end', 'ret')
    vm.wait('Šířka x výška')
    vm.keys(*['backspace'] * 10)
    vm.type('100x5\n')
    vm.wait('Nejmenší je 640x400')
    vm.keys('ret', 'ret', 'end', 'ret')
    vm.wait('Šířka x výška')
    vm.keys(*['backspace'] * 10)
    vm.type('1200x900\n')
    s = vm.wait('1200 x 900')
    check('NEULOŽENO' in s, 'vlastni rozliseni', s)
    vm.keys('esc', 'down', 'ret')
    vm.wait('Automaticky (DHCP)')
    vm.keys('down', 'ret')
    vm.wait('Nejdřív přepněte')
    vm.keys('ret', 'up', 'right')
    vm.wait('Ručně')
    for i, ip in enumerate(('192.168.50.7', '255.255.255.0', '10.9.9.9', '1.1.1.1')):
        vm.keys('down', 'ret')
        vm.wait('Čtyři čísla')
        vm.keys(*['backspace'] * 15)
        vm.type(ip + '\n')
        vm.wait(ip)
    vm.key('f2')
    vm.wait('není ve stejné síti')
    vm.keys('ret', 'up', 'ret')
    vm.wait('Čtyři čísla')
    vm.keys(*['backspace'] * 15)
    vm.type('192.168.50.1\n')
    vm.wait('192.168.50.1 ')
    vm.shot('22-sit')
    vm.keys('esc', 'down', 'ret', 'ret')              # HTTP server po startu
    vm.shot('23-web')
    vm.keys('esc', 'down', 'ret', 'ret')              # novy uzivatel
    vm.wait('Jméno (písmena')
    vm.type('eva\n')
    vm.wait('Nové heslo pro EVA')
    vm.type('abc\n')
    vm.wait('aspoň 4 znaků')
    vm.keys('ret', 'ret')
    vm.type('eva\n')
    vm.wait('Nové heslo pro EVA')
    vm.type('Heslo-1\n')
    vm.wait('Heslo znovu')
    vm.type('Heslo-1\n')
    vm.wait('Účet je vytvořený')
    vm.key('ret')
    s = vm.wait('přihlášen')
    check('EVA' in s, 'novy uzivatel v SETTINGS', s)
    vm.shot('24-uzivatele')
    vm.keys('home', 'up', 'down', 'ret')              # zmena hesla prvniho uctu
    vm.wait('současné heslo (EVA)')
    vm.type('Heslo-1\n')
    for w in ('Nové heslo pro EVA', 'Heslo znovu'):
        vm.wait(w)
        vm.type('Heslo-2\n')
    vm.wait('Heslo je změněné')
    vm.keys('ret', 'esc', 'down', 'ret')
    vm.wait('Pokusů před')
    vm.shot('25-zabezpeceni')
    vm.keys('down', 'down', 'right')                 # zamek po 1 minute
    vm.keys('esc', 'down', 'ret', 'right')
    vm.wait('Podrobný výpis')
    vm.shot('26-start')
    vm.key('f2')
    vm.wait('Změny se projeví')
    vm.keys('right', 'ret')
    vm.wait('PŘIPRAVEN')
    s = vm.cmd('type \\system\\settings.cfg')
    check(all(x in s for x in ('obraz_sirka=1200', 'sit_rucne=1', 'ip=192.168.50.7', 'brana=192.168.50.1', 'web_start=1', 'zamek_minut=1', 'start=1')),
          'soubor s nastavenim', s)


def po_restartu(img, tmp):
    global WWW2
    WWW2 = volny_port()
    host = f'{WWW2}:80:192.168.50.7'
    kw = {'net': f'user,id=n0,net=192.168.50.7/255.255.255.0,host=192.168.50.1,dhcpstart=192.168.50.7,hostfwd=tcp:127.0.0.1:{WWW2}-:80',
          'extra': ('-fw_cfg', 'name=opt/kalash/host,string=' + host, '-device', 'isa-debug-exit,iobase=0xf4,iosize=0x04')}
    vm = VM(img, tmp, size=(150, 56), **kw)
    for i in range(400):                             # podrobny vypis pri startu
        s = vm.screen()
        if 'e1000' in s and 'kernel' in s:
            vm.shot('27-vypis')
            break
        time.sleep(.03)
    s = vm.wait('Přihlaste se', 60)
    vm.shot('28-login')
    vm.key('f12')
    vm.type('eva\nHeslo-2\n')
    vm.wait('Vítejte!')
    vm.key('f12')
    s = vm.cmd('net')
    check('192.168.50.7' in s and '192.168.50.1' in s and '1.1.1.1' in s, 'rozliseni 1200x900 a pevna adresa', s)
    s = vm.cmd('ping 192.168.50.1 1', '1')
    c = http.client.HTTPConnection('127.0.0.1', WWW2, timeout=20)
    c.request('GET', '/')
    check('Tahle stránka' in c.getresponse().read().decode(), 'server se spustil po startu na pevne adrese')
    vm.shot('29-1200x900')
    vm.type('dir')
    vm.wait('Stanice je uzamčena', 80)
    vm.shot('30-zamek')
    vm.type('Heslo-2\n')
    s = vm.wait('PŘIPRAVEN')
    check(s.rstrip().count('>dir') and 'EVA' not in s.split('\n')[24], 'zamek po necinnosti vrati rozepsany radek', s)
    vm.key('ret')
    vm.wait('AUTOEXEC')

    vm.type('settings\n')                           # zmena site: spoustec musi QEMU pustit znovu
    vm.wait('Nastavení systému')
    vm.keys('down', 'ret', 'left')
    vm.wait('Automaticky')
    vm.key('f2')
    vm.wait('Změny se projeví')
    try:
        vm.key('ret')
    except (OSError, ValueError):
        pass
    check(vm.p.wait(timeout=15) == 99, 'restart po zmene site preda spoustecimu skriptu stav 99')

    vm = VM(img, tmp)                                # F8: vychozi rozliseni, hesla dal plati
    time.sleep(1)
    for _ in range(20):
        vm.key('f8')
        time.sleep(.2)
    vm.wait('Přihlaste se', 30)
    vm.key('f12')
    vm.type('eva\nHeslo-2\n')
    s = vm.wait('Nouzový start')
    check('Vítejte!' not in s, 'F8 spusti system s vychozim nastavenim', s)
    vm.cmd('user del eva', 'poslední účet')
    vm.key('ret')
    vm.wait('současné heslo')
    vm.type('Heslo-2\n')
    vm.wait('Účet smazán')
    check('EVA' not in vm.cmd('user').split('\n', 1)[1], 'smazani uctu')
    return vm


# ---- instalace na disk: kazdy radic zvlast, start z "flashky" a pak jen z ciloveho disku ----
RADICE = {
    'ide': ('IDE', ['-device', 'ide-hd,drive=t,bus=ide.0,unit=1,bootindex=2']),
    'sata': ('SATA', ['-device', 'ahci,id=s', '-device', 'ide-hd,drive=t,bus=s.0,bootindex=2']),
    'nvme': ('NVMe', ['-device', 'nvme,drive=t,serial=x1,bootindex=2']),
    'virtio-blk': ('VirtIO', ['-device', 'virtio-blk-pci,drive=t,bootindex=2']),
    'virtio-blk stary': ('VirtIO', ['-device', 'virtio-blk-pci,drive=t,bootindex=2,disable-modern=on']),
    'virtio-scsi': ('VirtIO', ['-device', 'virtio-scsi-pci,id=s', '-device', 'scsi-hd,drive=t,bus=s.0,scsi-id=3,bootindex=2']),
    'lsi': ('SCSI', ['-device', 'lsi53c895a,id=s', '-device', 'scsi-hd,drive=t,bus=s.0,scsi-id=2,bootindex=2']),
    'pvscsi': ('SCSI', ['-device', 'pvscsi,id=s', '-device', 'scsi-hd,drive=t,bus=s.0,bootindex=2']),
    'megasas': ('BIOS', ['-device', 'megasas,id=s', '-device', 'scsi-hd,drive=t,bus=s.0,bootindex=2']),
    'am53c974': ('BIOS', ['-device', 'am53c974,id=s', '-device', 'scsi-hd,drive=t,bus=s.0,bootindex=2']),
    'usb': ('BIOS', ['-device', 'usb-ehci,id=s', '-device', 'usb-storage,drive=t,bus=s.0,bootindex=2']),
}


def spravce(vm, chyby=False):
    """Pri instalaci: ucet admin s heslem."""
    vm.wait('Účet správce')
    s = vm.wait('Heslo znovu')
    check('admin' in s, 'instalace chce ucet spravce', s)
    if chyby:
        vm.type('abc\n')
        vm.wait('aspoň 4 znaků')
        vm.type('d\njine\n')
        vm.wait('Hesla se neshodují')
        vm.keys('esc')
        vm.wait('PŘIPRAVEN')
        vm.type('install\n')
        vm.wait('Na který disk')
        vm.key('ret')
        vm.wait('Účet správce')
        vm.shot('33-spravce')
    vm.type('tajne\ntajne\n')


def prihlas(vm):
    """Nainstalovany system pusti dovnitr jen spravce."""
    s = vm.wait('Přihlaste se', 60)
    check('Vítejte!' not in s, 'bez hesla se dovnitr neda', s)
    vm.type('admin\ntajne\n')
    vm.wait('Vítejte!', 20)


def flashka(tmp):
    img = os.path.join(tmp, 'usb.img')
    b = os.path.dirname(KERNEL)
    subprocess.run(['sh', HERE + '/mkusb.sh', BOOT, b + '/mbr.bin', KERNEL, img], check=True, stdout=subprocess.DEVNULL)
    return img


def z_flashky(usb, tmp, cil, **kw):
    return VM(usb, tmp, **kw, disk=['-drive', f'file={usb},format=raw,if=none,id=f', '-device', 'qemu-xhci,id=fx',
                              '-device', 'usb-storage,drive=f,bus=fx.0,bootindex=1', *cil])


def zkus_instalaci(name, shot=None):
    sbernice, args = RADICE[name]
    with tempfile.TemporaryDirectory() as tmp:
        usb, t = flashka(tmp), os.path.join(tmp, 'cil.img')
        subprocess.run(['truncate', '-s', '300M', t], check=True)
        if name in ('sata', 'usb'):                     # na disku uz neco je, treba Windows s GPT
            subprocess.run(['sfdisk', '-q', t], input='label: gpt\nsize=100M, type=uefi, name="EFI systém"\nname="Windows"\n', text=True, check=True)
        cil = ['-drive', f'file={t},format=raw,if=none,id=t', *args]
        vm = z_flashky(usb, tmp, cil)
        try:
            vm.wait('Jen vyzkoušet', 60)
            vm.key('ret')
            s = vm.wait('Na který disk')
            check(f' {sbernice} ' in s and '300 MB' in s, f'{name}: disk nalezen jako {sbernice}', s)
            vm.key('ret')
            spravce(vm, name == 'nvme')
            vm.wait('NENÁVRATNĚ')
            time.sleep(.3)                              # az se dokresli
            s = vm.screen()
            if name in ('sata', 'usb'):
                check('100 MB EFI systém' in s and 'Windows' in s, name + ': varovani ukaze oddily GPT', s)
            if shot:
                vm.shot(shot)
            vm.keys('right', 'ret')
            vm.wait('napište SMAZAT')
            vm.type('smazat\n')
            vm.wait('Vytáhněte', 60)
            vm.p.kill()
            vm.p.wait()
            v = os.path.join(tmp, 'svazek')
            subprocess.run(['dd', f'if={t}', f'of={v}', 'bs=1M', 'skip=1', 'status=none'], check=True)
            r = subprocess.run(['fsck.fat', '-n', v], capture_output=True, text=True)
            check(r.returncode == 0, name + ': fsck.fat bez chyb', r.stdout + r.stderr)
            vm = VM(t, tmp, disk=cil)
            prihlas(vm)
            vm.wait('PŘIPRAVEN')
            vm.key('f12')
            check(f'({sbernice})' in vm.cmd('vol'), name + ': nainstalovany system nastartoval', vm.screen())
            check('HAD' in vm.cmd('dir skripty'), name + ': soubory jsou zkopirovane')
            vm.type('echo zapsano > novy.txt\n')
            vm.wait('PŘIPRAVEN')
            check('\nzapsano' in vm.cmd('type novy.txt', '\nzapsano'), name + ': zapis')
            vm.type('exit\n')
            check(vm.p.wait(timeout=15) == 0, name + ': vypnuti pres ACPI')
            check(b'zapsano' in mt('mtype', '-i', t + '@@1M', '::/NOVY.TXT'), name + ': soubor je na disku')
            if name in ('sata', 'usb'):                 # aktualizace necha soubory byt
                vm = z_flashky(usb, tmp, cil)
                vm.wait('Jen vyzkoušet', 60)
                vm.key('ret')
                vm.wait('Na který disk')
                vm.key('ret')
                vm.wait('Aktualizovat')
                vm.key('ret')
                vm.wait('Vytáhněte', 60)
                vm.key('ret')                           # Restartovat; -no-reboot VM ukonci
                check(vm.p.wait(timeout=15) == 0, name + ': aktualizace a restart')
                check(b'zapsano' in mt('mtype', '-i', t + '@@1M', '::/NOVY.TXT'), name + ': soubory aktualizaci prezily')
        except Exception:
            if vm.p.poll() is None:
                vm.shot('chyba-instalace-' + name.replace(' ', '-'))
            raise
        finally:
            if vm.p.poll() is None:
                vm.p.kill()
                vm.p.wait()


def instalace(vm):
    vm.key('f12')
    check('běží z něj systém' in vm.cmd('disks'), 'DISKS', vm.screen())
    vm.type('install\n')
    vm.wait('žádný jiný není')
    vm.key('ret')
    vm.wait('PŘIPRAVEN')
    for n in ('ide', 'nvme', 'virtio-blk', 'lsi'):
        zkus_instalaci(n, '30-instalace' if n == 'nvme' else None)


def instalace2(vm):
    for n in ('sata', 'virtio-blk stary', 'pvscsi'):
        zkus_instalaci(n, '31-instalace-gpt' if n == 'sata' else None)


def instalace3(vm):
    for n in ('usb', 'megasas', 'virtio-scsi', 'am53c974'):
        zkus_instalaci(n)


def zkus_uefi(cil, klavesnice, shot=None, za_chodu=False, karta='e1000'):
    """Flashka pod UEFI, instalace na disk, start z nej, zmena rozliseni a tentyz disk v pocitaci s BIOSem."""
    def pripoj():
        if za_chodu:
            vm.qmp('device_add', driver='usb-kbd', bus='kx.0', id='kk')
            time.sleep(1.5)
    with tempfile.TemporaryDirectory() as tmp:
        usb, t = flashka(tmp), os.path.join(tmp, 'cil.img')
        subprocess.run(['truncate', '-s', '300M', t], check=True)
        disk = ['-drive', f'file={t},format=raw,if=none,id=t', '-device', cil + ',drive=t,bootindex=2']
        vm = z_flashky(usb, tmp, disk, uefi=True, extra=klavesnice)
        try:
            vm.wait('Jen vyzkoušet', 60)
            pripoj()
            vm.key('ret')
            vm.wait('Na který disk')
            vm.key('ret')
            spravce(vm)
            vm.wait('NENÁVRATNĚ')
            vm.keys('right', 'ret')
            vm.wait('napište SMAZAT')
            vm.type('smazat\n')
            vm.wait('Vytáhněte', 60)
            vm.key('ret')
            check(vm.p.wait(timeout=15) == 0, f'UEFI {cil}: instalace a restart')
            vm = VM(t, tmp, disk=disk, uefi=True, extra=klavesnice)
            prihlas(vm)
            vm.wait('PŘIPRAVEN')
            pripoj()
            vm.key('f12')
            check('start z UEFI' in vm.cmd('dmesg', 'start z UEFI'), f'UEFI {cil}: start z disku')
            vm.type('echo zapsano > novy.txt\n')
            vm.wait('PŘIPRAVEN')
            check('\nzapsano' in vm.cmd('type novy.txt', '\nzapsano'), f'UEFI {cil}: zapis')
            vm.type('settings\n')
            vm.wait('1024 x 768')
            vm.keys('ret', 'ret')
            vm.wait('Vlastní...')
            vm.keys('end', 'ret')
            vm.wait('Šířka x výška')
            vm.keys(*['backspace'] * 10)
            vm.type('1280x800\n')
            vm.wait('1280 x 800')
            vm.key('f2')
            time.sleep(.5)
            if shot:
                vm.shot(shot)
            vm.p.kill()
            vm.p.wait()
            vm = VM(t, tmp, disk=disk, uefi=True, extra=klavesnice, size=(160, 50), card=karta)
            prihlas(vm)
            vm.wait('PŘIPRAVEN')
            pripoj()
            check('UEFI, 1280x800x32' in vm.cmd('dmesg', 'UEFI, 1280x800x32'), f'UEFI {cil}: rozliseni ze SETTINGS')
            vm.key('f12')
            check('10.0.2.15' in vm.cmd('net', 'Odesláno'), f'UEFI {karta}: sit')
            check(vm.cmd('ping 10.0.2.2 2', 'Odesláno').count('ms') >= 2, f'UEFI {karta}: ping')
            if 'usb-mouse' in ' '.join(klavesnice):
                check('myší 1' in vm.cmd('dmesg', 'myší 1'), f'UEFI {cil}: USB mys', vm.screen())
                posun(vm, -3000, -3000)
                posun(vm, 81, 161)
            else:
                vm.mys(10, 10)
            check((10, 10) in ukazatel(vm), f'UEFI {cil}: ukazatel mysi', ukazatel(vm))
            vm.qmp('system_powerdown')
            check(vm.p.wait(timeout=15) == 0, f'UEFI {cil}: vypnuti tlacitkem')
            vm = VM(t, tmp, disk=disk, size=(160, 50))
            prihlas(vm)
            vm.wait('PŘIPRAVEN')
            vm.key('f12')
            check('\nzapsano' in vm.cmd('type novy.txt', '\nzapsano'), f'UEFI {cil}: tentyz disk startuje i z BIOSu')
        except Exception:
            if vm.p.poll() is None:
                vm.shot('chyba-uefi-' + cil.split(',')[0])
            raise
        finally:
            if vm.p.poll() is None:
                vm.p.kill()
                vm.p.wait()


def zkus_cd(name, args, uefi, znovu):
    """Instalacni CD (nebo totez na flashce): start, zapis do svazku v pameti, instalace a start z disku."""
    with tempfile.TemporaryDirectory() as tmp:
        t, b = os.path.join(tmp, 'cil.img'), os.path.dirname(KERNEL)
        raw, iso = os.path.join(tmp, 'cd.raw'), os.path.join(tmp, 'k.iso')
        subprocess.run(['sh', HERE + '/mkusb.sh', BOOT, b + '/mbr.bin', KERNEL, raw], check=True, stdout=subprocess.DEVNULL, env={**os.environ, 'SECS': '32768'})
        subprocess.run([sys.executable, HERE + '/mkiso.py', raw, b + '/cdboot.bin', iso], check=True, stdout=subprocess.DEVNULL)
        subprocess.run(['truncate', '-s', '300M', t], check=True)
        cil = ['-device', 'virtio-scsi-pci,id=cil', '-drive', f'file={t},format=raw,if=none,id=t', '-device', 'scsi-hd,drive=t,bus=cil.0,bootindex=2']
        cd = ['-drive', f'file={iso},format=raw,if=none,id=c,readonly=on', *args]
        vm = VM(iso, tmp, disk=cd + cil, uefi=uefi, extra=('-m', '256'))
        try:
            vm.wait('Jen vyzkoušet', 60)
            vm.keys('right', 'ret', 'f12')
            vm.wait('PŘIPRAVEN')
            if 'usb-storage' not in ' '.join(args) or uefi:
                s = vm.cmd('disks')
                check('RAM' in s and 'běží z něj systém' in s, name + ': system bezi z pameti', s)
                vm.type('echo zapsano > novy.txt\n')
                vm.wait('PŘIPRAVEN')
                check('\nzapsano' in vm.cmd('type novy.txt', '\nzapsano'), name + ': zapis do pameti')
            vm.type('install\n')
            vm.wait('Na který disk')
            vm.key('ret')
            spravce(vm)
            vm.wait('NENÁVRATNĚ')
            vm.keys('right', 'ret')
            vm.wait('napište SMAZAT')
            vm.type('smazat\n')
            vm.wait('Vytáhněte', 60)
            vm.key('ret')
            check(vm.p.wait(timeout=15) == 0, name + ': instalace a restart')
            for u in znovu:
                vm = VM(t, tmp, disk=cil, uefi=u)
                prihlas(vm)
                vm.p.kill()
                vm.p.wait()
                check(True, f'{name}: start z disku pres {"UEFI" if u else "BIOS"}')
        except Exception:
            if vm.p.poll() is None:
                vm.shot('chyba-cd')
            raise
        finally:
            if vm.p.poll() is None:
                vm.p.kill()
                vm.p.wait()


def cd(vm):
    zkus_cd('CD IDE', ['-device', 'ide-cd,drive=c,bus=ide.1,bootindex=1'], False, [False])
    zkus_cd('CD AHCI', ['-device', 'ahci,id=s', '-device', 'ide-cd,drive=c,bus=s.0,bootindex=1'], False, [False])


def cd2(vm):
    zkus_cd('CD VirtIO SCSI', ['-device', 'virtio-scsi-pci,id=s', '-device', 'scsi-cd,drive=c,bus=s.0,bootindex=1'], False, [False])
    zkus_cd('ISO na flashce', ['-device', 'qemu-xhci,id=s', '-device', 'usb-storage,drive=c,bus=s.0,bootindex=1'], False, [False])


def cd_uefi(vm):
    zkus_cd('CD UEFI', ['-device', 'ide-cd,drive=c,bus=ide.1,bootindex=1'], True, [False, True])


def cd_uefi2(vm):
    zkus_cd('ISO na flashce UEFI', ['-device', 'qemu-xhci,id=s', '-device', 'usb-storage,drive=c,bus=s.0,bootindex=1'], True, [True])


def uefi(vm):
    zkus_uefi('nvme,serial=x1', ['-device', 'qemu-xhci,id=kx', '-device', 'usb-kbd,bus=kx.0'], '32-uefi')


def uefi2(vm):                                          # klavesnice za dvema rozbocovaci
    zkus_uefi('ide-hd,bus=ide.1', ['-device', 'qemu-xhci,id=kx', '-device', 'usb-hub,bus=kx.0,port=1', '-device', 'usb-hub,bus=kx.0,port=1.2',
                                   '-device', 'usb-kbd,bus=kx.0,port=1.2.3', '-device', 'usb-mouse,bus=kx.0,port=1.2.4', '-machine', 'i8042=off'], karta='virtio-net-pci')


def uefi3(vm):
    zkus_uefi('virtio-blk-pci', ['-device', 'nec-usb-xhci,id=kx'], za_chodu=True, karta='rtl8139')


PARTS = [nastaveni, sprava, instalace, instalace2, instalace3, editor, soubory, adresare, commander, skripty, textovy_rezim, grafika, priklady, priklady2, navod, navod_text,
         jazyk2, ukazky, sit, karty, karty2, jednotky, prava, nahravani, aktualizace, mys, zvuk, domena, internet, terminal, terminal_text, menu, menu_text, zalozky, zalozky_text, autorun, autorun_text, inteligence, pomucky,
         relace, relace_text, relace_ucty,
         server, cd, cd2, uefi, uefi2, uefi3, cd_uefi, cd_uefi2]
TEXT = [textovy_rezim, navod_text, terminal_text, menu_text, zalozky_text, autorun_text, relace_text]
AFTER = {editor: persistence, sprava: prihlaseni, sit: stazene, nastaveni: po_restartu, inteligence: inteligence_po, autorun: autorun_po, relace: relace_po,
         relace_text: relace_text_po, relace_ucty: relace_ucty_po}
if not os.path.exists(OVMF + '/OVMF_CODE_4M.fd'):
    print('Testy UEFI se preskakuji, chybi balicek ovmf')
    PARTS = [p for p in PARTS if p not in (uefi, uefi2, uefi3, cd_uefi, cd_uefi2)]
if not all(shutil.which(x) for x in ('samba', 'samba-tool', 'unshare', 'nsenter')) or os.geteuid():
    print('Test Active Directory se preskakuje, chybi balicek samba-ad-dc nebo root')
    PARTS.remove(domena)
if len(sys.argv) > 4:                               # jen vybrane casti
    PARTS = [p for p in PARTS if p.__name__ in sys.argv[4].split(',')]
start = time.time()
webtmp = tempfile.TemporaryDirectory()
WEB = web(webtmp.name)[0]
with ThreadPoolExecutor(max(1, min(len(PARTS), (os.cpu_count() or 2) * 3 // 2))) as ex:
    errors = [e for e in ex.map(run_part, PARTS) if e]
for e in errors:
    print('SELHALO', e)
print(f'{passed} kontrol v poradku, {len(errors)} casti selhalo ({time.time() - start:.0f} s)')
sys.exit(bool(errors))
