#!/usr/bin/env python3
"""Сверка PSD сторонней читалкой (psd-tools): слои, имена, режимы, непрозрачность, обтравка, маски, группы,
точки каждого слоя и готовая картинка. Запуск: psd_check.py <папка с test.psd, layers.json и картинками слоёв>.
Папку делает автотест test_engine при переменной TRANSBIK_PSD_DUMP."""
import json, sys
import numpy as np
from PIL import Image
from psd_tools import PSDImage

d = sys.argv[1]
psd = PSDImage.open(f"{d}/test.psd")
want = json.load(open(f"{d}/layers.json", encoding="utf-8"))
errors = []
checked = 0

def err(msg):
    errors.append(msg)

def key(layer):
    v = layer.blend_mode
    return v.value.decode() if hasattr(v, "value") else str(v)

def check_adjust(l, a, where):
    """Корректирующий слой: вид и все числа настроек — как мы их задали."""
    from psd_tools.constants import Tag
    blocks = l._record.tagged_blocks
    kind = a["type"]
    if l.kind != kind:
        err(f"{where}: вид слоя «{l.kind}», ждали «{kind}»"); return
    if kind == "invert":
        if blocks.get_data(Tag.INVERT) is None and Tag.INVERT not in blocks: err(f"{where}: нет блока инверсии")
    elif kind == "levels":
        recs = [(r.input_floor, r.input_ceiling, r.output_floor, r.output_ceiling, r.gamma) for r in blocks.get_data(Tag.LEVELS)]
        want4 = [tuple(x) for x in a["levels"]]
        if recs[:4] != want4: err(f"{where}: уровни {recs[:4]}, ждали {want4}")
        if any(r != (0, 255, 0, 255, 100) for r in recs[4:]): err(f"{where}: лишние записи уровней не пустые")
    elif kind == "curves":
        c = blocks.get_data(Tag.CURVES)
        want_c = [(i, [tuple(p) for p in pts]) for i, pts in enumerate(a["curves"]) if len(pts) >= 2]
        bits = sum(1 << i for i, _ in want_c)
        if c.count_map != bits: err(f"{where}: каналы кривых {c.count_map}, ждали {bits}")
        got = [[tuple(p) for p in pts] for pts in c.data]
        if got != [pts for _, pts in want_c]: err(f"{where}: точки кривых {got}")
        extra = [(it.channel_id, [tuple(p) for p in it.points]) for it in c.extra]
        if extra != want_c: err(f"{where}: вторая запись кривых {extra}")
    elif kind == "huesaturation":
        h = blocks.get_data(Tag.HUE_SATURATION)
        hue = a["hue"] % 360
        tint = (round(hue - 360 if hue > 180 else hue), round(a["saturation"]), round(a["lightness"]))
        if a["colorize"]:
            if not h.enable or tuple(h.colorization) != tint: err(f"{where}: тонирование {h.enable} {h.colorization}, ждали {tint}")
        else:
            m = (round(a["hue"]), round(a["saturation"]), round(a["lightness"]))
            if h.enable or tuple(h.master) != m: err(f"{where}: тон/насыщенность {h.enable} {h.master}, ждали {m}")
        if len(h.items) != 6 or any(tuple(it[1]) != (0, 0, 0) for it in h.items): err(f"{where}: отдельные цвета не пустые")
    elif kind == "colorbalance":
        b = blocks.get_data(Tag.COLOR_BALANCE)
        got = [tuple(b.shadows), tuple(b.midtones), tuple(b.highlights)]
        want_b = [tuple(round(v) for v in r) for r in a["balance"]]
        if got != want_b or bool(b.luminosity) != a["preserve"]: err(f"{where}: баланс {got} {b.luminosity}, ждали {want_b} {a['preserve']}")
    elif kind == "blackandwhite":
        d = blocks.get_data(Tag.BLACK_AND_WHITE)
        got = [int(d.get(k)) for k in (b"Rd  ", b"Yllw", b"Grn ", b"Cyn ", b"Bl  ", b"Mgnt")]
        if got != [round(v) for v in a["bw"]]: err(f"{where}: чёрно-белое {got}, ждали {a['bw']}")
        if bool(d.get(b"useTint")): err(f"{where}: включён оттенок")
    elif kind == "brightnesscontrast":
        b = blocks.get_data(Tag.BRIGHTNESS_AND_CONTRAST)
        if (b.brightness, b.contrast) != (round(a["brightness"]), round(a["contrast"])): err(f"{where}: старый блок яркости {b.brightness} {b.contrast}")
        d = blocks.get_data(Tag.CONTENT_GENERATOR_EXTRA_DATA)
        got = (int(d.get(b"Brgh")), int(d.get(b"Cntr")), bool(d.get(b"useLegacy")))
        if got != (round(a["brightness"]), round(a["contrast"]), False): err(f"{where}: яркость/контраст {got}")

def check(layers, wanted, path=""):
    global checked
    layers = list(layers)  # psd-tools отдаёт слои снизу вверх
    if len(layers) != len(wanted):
        err(f"{path}: слоёв {len(layers)}, ждали {len(wanted)}")
        return
    for l, w in zip(layers, wanted):
        name = w["name"] or w["id"]
        where = f"{path}/{name}"
        checked += 1
        if l.name != name: err(f"{where}: имя «{l.name}»")
        if l.is_group() != w["group"]: err(f"{where}: группа/слой перепутаны")
        if l.visible != w["visible"]: err(f"{where}: видимость {l.visible}")
        if l.opacity != w["opacity"]: err(f"{where}: непрозрачность {l.opacity}, ждали {w['opacity']}")
        if bool(l.clipping) != w["clip"]: err(f"{where}: обтравка {l.clipping}")
        k = key(l).strip()
        if w.get("adjust"):
            check_adjust(l, w["adjust"], where)
        if w["group"]:
            exp = "pass" if w["pass"] else w["blend"].strip()
            if k != exp: err(f"{where}: режим группы {k}, ждали {exp}")
            check(l, w["children"], where)
            continue
        if k != w["blend"].strip(): err(f"{where}: режим {k}, ждали {w['blend']}")
        if w["w"]:
            if (l.left, l.top, l.width, l.height) != (w["x"], w["y"], w["w"], w["h"]):
                err(f"{where}: место {(l.left, l.top, l.width, l.height)}")
            src = np.asarray(Image.open(f"{d}/{w['id']}.png").convert("RGBA"))
            got = np.asarray(l.topil().convert("RGBA"))
            if got.shape != src.shape or not np.array_equal(got, src):
                err(f"{where}: точки слоя не совпали")
        if w["mask"]:
            if l.mask is None:
                err(f"{where}: маски нет")
            else:
                m = np.asarray(Image.open(f"{d}/{w['id']}.mask.png").convert("L"))
                got = np.asarray(l.mask.topil().convert("L"))
                bg = l.mask.background_color
                out = w["maskOutside"]
                if out in (0, 255):
                    if bg != out: err(f"{where}: маска снаружи {bg}, ждали {out}")
                    if (l.mask.left, l.mask.top) != (w["maskX"], w["maskY"]) or not np.array_equal(got, m):
                        err(f"{where}: маска не совпала")
                else:
                    # серое «снаружи»: маска расширена на всю страницу, внутри — исходная, вокруг — это серое
                    ox, oy = w["maskX"] - l.mask.left, w["maskY"] - l.mask.top
                    inner = got[oy:oy + m.shape[0], ox:ox + m.shape[1]]
                    rest = got.copy(); rest[oy:oy + m.shape[0], ox:ox + m.shape[1]] = out
                    if not np.array_equal(inner, m) or not (rest == out).all():
                        err(f"{where}: расширенная маска не совпала")
                    if l.mask.left > 0 or l.mask.top > 0 or l.mask.right < psd.width or l.mask.bottom < psd.height:
                        err(f"{where}: расширенная маска не покрывает страницу")
        elif l.mask is not None:
            err(f"{where}: лишняя маска")

check(psd, want)
comp = np.asarray(Image.open(f"{d}/composite.png").convert("RGB"))
if (psd.width, psd.height) != (comp.shape[1], comp.shape[0]):
    err(f"размер страницы {psd.width}×{psd.height}")
merged = np.asarray(psd.topil().convert("RGB"))
if not np.array_equal(merged, comp):
    err("готовая картинка внутри PSD не совпала с нашей")
# Читалка складывает слои сама, своими формулами: близость к нашей готовой картинке (не точка в точку —
# формулы у неё свои, и «Затухание» со случайными точками она не повторяет)
try:
    own = np.asarray(psd.composite(force=True).convert("RGB")).astype(int)
    diff = np.abs(own - comp.astype(int))
    print(f"сложение слоёв читалкой (корректирующие слои она не применяет, поэтому отличие большое): среднее {diff.mean():.2f} из 255, точек с отличием больше 8 — {(diff.max(axis=2) > 8).mean() * 100:.1f}%")
except Exception as e:  # сложение — дополнительная сверка, не обязательная
    print("сложение слоёв читалкой не удалось:", e)
if errors:
    print("PSD: ОШИБКИ")
    for e in errors[:40]: print(" -", e)
    sys.exit(1)
print(f"psd-ok: проверено слоёв и групп {checked}, точки слоёв, маски и готовая картинка совпали")
