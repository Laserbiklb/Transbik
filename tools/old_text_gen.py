"""Эталон подготовки текста и пометок оформления из старого typeset.py."""
import json, os, sys
from PIL import ImageFont
_tt = ImageFont.truetype
ImageFont.truetype = lambda font=None, size=10, index=0, encoding="", layout_engine=None: _tt(font, size, index, encoding, ImageFont.Layout.BASIC)
from core import typeset as T
OUT, FONT_DIR, FONTS = sys.argv[1], sys.argv[2], sys.argv[3].split(",")
OWN = len(sys.argv) > 4
TEXTS = ["Привет, «мир» — это я…", "  много   пробелов \n\n\n вторая строка \r\n  ", "Ёж и ёлка", "волна ～ и ещё 〜 и ~", "“quotes” ‘and’ – dashes — end", "ß straße ǅ ﬁ",
         "**жирный** //курсив// __под__ {s}зач{/s}", "{#FF3300}цвет{/} и {#00aa00}ещё{/} и {#ff3300}снова{/}", "{=120%,-8°,4px}буквы{/=} {=4px}сдвиг{/=} {=50%}мелко{/=}",
         "{=}пусто{/=} {=abc} {=9999%,999°,-9999px}край{/=}", "без пометок", "**незакрытый жирный", "//a// **b** //c//", "смайл ♥ ★ → 日本語 😀", "\n\nтолько\nпереносы\n\n",
         "Tab\tи неразрывный", "ЗАГЛАВНЫЕ и строчные Mixed", "1,5 кг — 20% скидка №5", "{#12345}не цвет{/} {s}{/s}", "a{=1,5%}b{/=}c{=-3.5°}d"]
res = {"marks": [], "prepare": [], "glyphs": []}
for t in TEXTS:
    letters = []
    marked, colors = T.mark_styles(t, letters)
    res["marks"].append({"text": t, "marked": marked, "colors": colors, "letters": [list(v) for v in letters], "plain": T.plain(t)})
CHARS = "AaЯяЁё«»„“”’‘—–…~～〜∼˜♥★→日😀ß№% \t!?.,-0123456789ЪъЫыІіҐґ@#$&*()[]{}<>|\\/^_`"
for fn in FONTS:
    path = os.path.join(FONT_DIR, fn)
    res["glyphs"].append({"font": fn, "own": OWN, "has": {ch: bool(T.has_glyph(path, ch)) for ch in CHARS}})
    for t in TEXTS:
        for upper in (False, True):
            src = T.mark_styles(t)[0]
            out, missing = T.prepare_text(src, path, upper)
            res["prepare"].append({"font": fn, "own": OWN, "text": src, "upper": upper, "out": out, "missing": missing})
json.dump(res, open(OUT, "w", encoding="utf-8"), ensure_ascii=False)
print(len(res["marks"]), len(res["prepare"]), len(res["glyphs"]))
