"""Эталон шага «Перевод» из старого Transbik: текст для ChatGPT (части, номера), разбор ответа и итог вставки.

Функции берутся прямо из old/app/core/project.py (parts, _num_ranges, export_text, import_text, parse_answer,
PROMPT_HEAD) без загрузки всего модуля — ему нужны OpenCV и прочее, чего для этого не надо.
Запуск: python3 tools/old_translate_gen.py old/app/core/project.py tests/golden/translate.json
"""
import ast, copy, json, random, re, sys

SRC, OUT = sys.argv[1], sys.argv[2]
tree = ast.parse(open(SRC, encoding="utf-8").read())
ns = {"re": re, "Path": __import__("pathlib").Path}
methods = {}
for node in tree.body:
    if isinstance(node, ast.FunctionDef) and node.name == "parse_answer":
        exec(compile(ast.Module([node], []), SRC, "exec"), ns)
    if isinstance(node, ast.Assign) and any(getattr(t, "id", "") == "PROMPT_HEAD" for t in node.targets):
        exec(compile(ast.Module([node], []), SRC, "exec"), ns)
    if isinstance(node, ast.ClassDef) and node.name == "Project":
        for f in node.body:
            if isinstance(f, ast.FunctionDef) and f.name in ("parts", "_num_ranges", "export_text", "import_text"):
                methods[f.name] = f
assert "parse_answer" in ns and "PROMPT_HEAD" in ns and len(methods) == 4, (list(ns), list(methods))
cls = ast.ClassDef(name="Old", bases=[], keywords=[], body=list(methods.values()), decorator_list=[], type_params=[])
exec(compile(ast.fix_missing_locations(ast.Module([cls], [])), SRC, "exec"), ns)
Old = ns["Old"]
Old.page = lambda self, i: self.data["pages"][i]
Old.save = lambda self: None

rnd = random.Random(20261217)
EN = ["WAIT UP!", "WE'RE GOING TO BE LATE AGAIN.", "SPLASH", "LOOK AT THE SKY.", "SO WHAT?", "IT'S GOING TO POUR.", "CLOSED",
      "©2026 STUDIO", "HEY! WHERE ARE YOU GOING?!", "BOOM!", "I KNOW. I'LL BE QUICK.", "OK", "A", "...THANKS.", "WHAT DO YOU MEAN, NO?"]
RU = ["ПОДОЖДИ!", "МЫ ОПЯТЬ ОПОЗДАЕМ.", "ПЛЮХ", "ПОСМОТРИ НА НЕБО.", "И ЧТО?", "СЕЙЧАС ХЛЫНЕТ.", "БУМ!", "ЛАДНО", "НУ",
      "ЭЙ! ТЫ КУДА СОБРАЛСЯ?!", "ДОЖДЬ ВОТ-ВОТ НАЧНЁТСЯ…", "ОЧЕНЬ ДЛИННЫЙ ПЕРЕВОД, КОТОРЫЙ ТОЧНО НЕ ПОХОЖ НА ОРИГИНАЛ ПО ДЛИНЕ, СОВСЕМ",
      "[ЗВУК] ХЛОП", "**ЖИРНО**", "«В КАВЫЧКАХ»", "«ДВА» И «ДВА»", "“ТАК”", "ПРОПУСК", "пропущено", "-", "—", "[надпись на вывеске]",
      "(мусор)", "<тег>", "", "МНОГО   ПРОБЕЛОВ  ", "*звёзды*", "АБВ: ГДЕ"]


def chapter():
    pages, n = [], 0
    for i in range(rnd.randint(1, 9)):
        items = []
        for _ in range(rnd.randint(0, 6)):
            n += rnd.choice([1, 1, 1, 2, 7])          # дыры в номерах — удалённые фразы, добавленные вручную
            kind = rnd.choice(["dialog"] * 6 + ["sfx", "sfx", "skip"])
            ru = rnd.choice(["", "", "", "-", rnd.choice(RU[:10])])
            items.append({"n": n, "kind": kind, "en": rnd.choice(EN), "ru": ru})
        pages.append({"file": f"{i + 1:02d}.png", "items": items})
    return {"pages": pages, "opts": {"per_part": rnd.choice([1, 2, 3, 10])}}


def answer(data):
    nums = [it["n"] for p in data["pages"] for it in p["items"] if it["kind"] != "skip"]
    lines = []
    if rnd.random() < 0.3:
        lines.append("```")
    shift = rnd.choice([0, 0, 0, 1 - (nums[0] if nums else 1)])      # ChatGPT начал нумерацию с 1
    for k in nums:
        r = rnd.random()
        if r < 0.1:
            continue                                                  # пропустил
        num = k + shift
        t = rnd.choice(RU)
        style = rnd.choice(["{}. {}", "{}) {}", "{}: {}", "**{}.** {}", "{}.{}", "* {1}", "• {1}", "- {1}", "{}. {}\n{}"])
        if style == "{}. {}\n{}":
            lines.append(f"{num}. {t}\nпродолжение строки")
        elif style == "- {1}" and rnd.random() < 0.3:
            lines.append(f"{num}. -")
            lines.append("- -")                                       # вложенный пустой пункт
        else:
            lines.append(style.format(num, t))
        if rnd.random() < 0.05:
            lines.append("=== Страница ===")
        if rnd.random() < 0.05:
            lines.append("")
    if rnd.random() < 0.2:
        lines.append("99999. лишний номер")
    if rnd.random() < 0.3:
        lines.append("```")
    return "\r\n".join(lines) if rnd.random() < 0.2 else "\n".join(lines)


HEAD = ns["PROMPT_HEAD"].strip()


def body(t):
    """Текст без инструкции: она одна на все случаи и хранится один раз."""
    assert not t or t.startswith(HEAD), t[:80]
    return t[len(HEAD):] if t else t


cases = []
for _ in range(300):
    data = chapter()
    pr = Old()
    pr.data = copy.deepcopy(data)
    ex = []
    nparts = len(pr.parts())
    for part in range(nparts):
        ex.append(pr.export_text(part))
    miss = pr.export_text(0, only_missing=True)
    text = answer(data)
    expected = [it["n"] for p in data["pages"] for it in p["items"] if it["kind"] != "skip"]
    parsed = ns["parse_answer"](text, expected)
    res = pr.import_text(text)
    after = [[it["ru"] for it in p["items"]] for p in pr.data["pages"]]
    cases.append({"data": data, "export": [{"text": body(e["text"]), "count": e["count"], "pages": e.get("pages", [])} for e in ex],
                  "missing": {"text": body(miss["text"]), "count": miss["count"], "pages": miss.get("pages", [])},
                  "answer": text, "parsed": {str(k): v for k, v in parsed.items()},
                  "result": {"matched": res["matched"], "missing": res["missing"], "got": res["got"], "replaced": res["replaced"],
                             "suspicious": res["suspicious"], "unknown": res["unknown"]},
                  "after": after, "undo": pr.data["undo"]})
json.dump({"prompt": HEAD, "cases": cases}, open(OUT, "w", encoding="utf-8"), ensure_ascii=False, separators=(",", ":"))
print(len(cases), "случаев")
