#!/usr/bin/env python3
"""Etat de l'hote pour l'interface : une ligne JSON toutes les 3 secondes.

{"ligne": bool, "ms": float|null, "steam": bool, "nom": str|null, "jeu": str|null, "sur": bool}
"sur" : la recherche de jeu a repondu. Le jeu en cours est lu par SSH. Sans acces SSH, il reste inconnu (null).
"""
import json, re, signal, socket, subprocess, sys, threading, time

# Execute sur l'hote. Un jeu occupe beaucoup de memoire video ET dessine ;
# un modele d'IA remplit la memoire sans dessiner, le bureau et les navigateurs sont exclus.
DISTANT = r'''
import glob, json, os, re, socket, time
IGNORE = re.compile(r"^(kwin|plasma|Xwayland|steam|gamescope|xdg-desk|krdp|gnome-shell|firefox|obs|mpv|vlc)", re.I)
def etats():
    r = {}
    for p in glob.glob("/proc/[0-9]*"):
        vus, vram, gfx = set(), 0, 0
        try:
            for f in os.listdir(p + "/fd"):
                try:
                    if not os.readlink(p + "/fd/" + f).startswith("/dev/dri/"): continue
                    t = open(p + "/fdinfo/" + f).read()
                except OSError: continue # fichier ferme entre-temps par le programme
                c = re.search(r"drm-client-id:\s*(\d+)", t)
                if not c or c[1] in vus: continue
                vus.add(c[1])
                m = re.search(r"drm-(?:memory|total)-vram:\s*(\d+)", t); vram += int(m[1]) if m else 0
                m = re.search(r"drm-engine-gfx:\s*(\d+)", t); gfx += int(m[1]) if m else 0
            if vram > 300 * 1024: r[p] = (vram, gfx)
        except OSError: pass
    return r
def nom(p):
    cmd = open(p + "/cmdline").read().split("\0")
    comm = open(p + "/comm").read().strip()
    tout = " ".join(cmd)
    if IGNORE.match(comm) or "--type=gpu-process" in tout: return None
    if "minecraft" in tout.lower(): return "Minecraft"
    chemin = cmd[0].replace("\\", "/")
    m = re.search(r"/steamapps/common/([^/]+)/", tout.replace("\\", "/")) or re.search(r"/[^/]*Games/([^/]+)/", chemin, re.I)
    return m[1] if m else re.sub(r"(-Win64-Shipping)?\.exe$", "", chemin.rsplit("/", 1)[-1], flags=re.I) or comm
def steam():
    return any(l.split()[1].endswith(":699C") for n in ("udp", "udp6") for l in open("/proc/net/" + n).readlines()[1:])
avant, pause = etats(), 0.5
while True:
    time.sleep(pause); pause = 3
    ici, jeu = etats(), None
    for p, (v, g) in sorted(ici.items(), key=lambda x: -x[1][0]):
        # Deja 5 s de dessin au total, ou en train de dessiner : un jeu en pause compte aussi.
        if g > 5e9 or (p in avant and g > avant[p][1]):
            try: jeu = nom(p)
            except OSError: jeu = None
            if jeu: break
    avant = ici
    print(json.dumps({"nom": socket.gethostname(), "steam": steam(), "jeu": jeu}), flush=True)
'''

hote = sys.argv[1] if len(sys.argv) > 1 else ""
if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._:-]*", hote):
    sys.exit("hote invalide")
dernier, recu, ssh = {}, 0.0, None


def lire(p):
    global dernier, recu
    for ligne in p.stdout:
        try:
            dernier, recu = json.loads(ligne), time.monotonic()
        except ValueError:
            pass


def ouvrir():
    p = subprocess.Popen(["ssh", "-T", "-o", "BatchMode=yes", "-o", "ConnectTimeout=5", "-o", "ServerAliveInterval=4",
                          "-o", "ServerAliveCountMax=2", hote, "python3 -I -u -"],
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    try:
        p.stdin.write(DISTANT)
        p.stdin.close()
    except OSError:
        pass
    threading.Thread(target=lire, args=(p,), daemon=True).start()
    return p


def ping():
    r = subprocess.run(["ping", "-n", "-c", "1", "-W", "2", hote], capture_output=True, text=True, env={"LC_ALL": "C", "PATH": "/usr/bin:/bin:/usr/sbin:/sbin"})
    m = re.search(r"time=([\d.]+)", r.stdout)
    return float(m[1]) if m else None


def port():
    try:
        socket.create_connection((hote, 27036), 2).close()
        return True
    except OSError:
        return False


signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
try:
    essai = -99.0
    while True:
        debut = time.monotonic()
        if (ssh is None or ssh.poll() is not None) and debut - essai > 8:
            ssh, essai = ouvrir(), debut
        ms = ping()
        frais = time.monotonic() - recu < 8 and bool(dernier)
        ouvert = dernier["steam"] if frais else port()
        print(json.dumps({"ligne": ms is not None or frais or ouvert, "ms": ms, "steam": ouvert,
                          "nom": dernier.get("nom"), "jeu": dernier["jeu"] if frais else None, "sur": frais}), flush=True)
        # Premiere reponse vite, ensuite toutes les 3 s.
        time.sleep(max(0.0, (3 if frais else 1) - (time.monotonic() - debut)))
except (BrokenPipeError, KeyboardInterrupt):
    pass
finally:
    if ssh:
        ssh.terminate()
