"""Страницы Pepper&Carrot (David Revoy, CC BY 4.0, www.peppercarrot.com) для проверок чистки и разбора:
английская версия (с пузырями и текстом) и версия без текста (без пузырей — у Pepper&Carrot пузыри рисуются вместе
с текстом). Набор закреплён: каждый файл проверяется по SHA-256 (tools/peppercarrot.json).

Запуск: python3 tools/get_peppercarrot.py ПАПКА [--pin]  (--pin — записать суммы заново, только при смене набора)"""
import hashlib, json, os, sys, urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
PIN = os.path.join(HERE, "peppercarrot.json")
BASE = "https://www.peppercarrot.com/0_sources"
EPISODES = ["ep06_The-Potion-Contest", "ep11_The-Witches-of-Chaosah", "ep21_The-Magic-Contest", "ep30_Need-a-Hug", "ep36_The-Surprise-Attack"]
PAGES = ["01", "02", "03"]


def files():
    for ep in EPISODES:
        n = ep[2:4]
        for p in PAGES:
            yield f"{ep}/low-res/en_Pepper-and-Carrot_by-David-Revoy_E{n}P{p}.jpg", f"en/E{n}P{p}.jpg"
            yield f"{ep}/low-res/gfx-only/gfx_Pepper-and-Carrot_by-David-Revoy_E{n}P{p}.jpg", f"gfx/E{n}P{p}.jpg"


def main():
    out = sys.argv[1]
    pin = "--pin" in sys.argv
    sums = {} if pin else json.load(open(PIN, encoding="utf-8"))
    for url, name in files():
        path = os.path.join(out, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        if not pin and os.path.isfile(path) and hashlib.sha256(open(path, "rb").read()).hexdigest() == sums[name]:
            continue
        data = urllib.request.urlopen(f"{BASE}/{url}", timeout=60).read()
        h = hashlib.sha256(data).hexdigest()
        if pin:
            sums[name] = h
        elif h != sums[name]:
            sys.exit(f"{name}: сумма не совпала — на сайте файл поменялся")
        open(path, "wb").write(data)
    if pin:
        json.dump(sums, open(PIN, "w", encoding="utf-8"), indent=1, sort_keys=True)
    print(f"Pepper&Carrot: {len(sums)} файлов в {out}")


main()
