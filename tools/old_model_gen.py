"""Эталон для автотеста modelLikeOldTransbik: функции перевода моделью старого Transbik (old/app/core/translate.py
и Project.translate_model) на случайных данных. Выход — tests/golden/model.json.
Запуск: python3 tools/old_model_gen.py"""
import ast, json, random, re, os
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
src = open(os.path.join(root, "old/app/core/translate.py"), encoding="utf-8").read()
ns = {"re": re}
mod = ast.parse(src)
keep = [n for n in mod.body if isinstance(n, ast.FunctionDef) and n.name in ("_base", "numbered")
        or isinstance(n, ast.Assign) and any(getattr(t, "id", "") in ("DEFAULT_URL", "SYSTEM") for t in n.targets)]
exec(compile(ast.Module(keep, []), "translate", "exec"), ns)

# из Project.translate_model — дословно
def clean(t):
    t = re.sub(r"^\[(ЗВУК|SFX|звук)\]\s*", "", t).strip().strip("*").strip()
    if len(t) >= 2 and t[0] in "«\"“" and t[-1] in "»\"”" and t.count(t[0]) == 1:
        t = t[1:-1].strip()
    if t in ("-", "—", "–", ""):
        t = "-"
    return t

def batches(pages):
    out, cur, size = [], [], 0
    for i, its in enumerate(pages):
        if not its:
            continue
        if cur and size + len(its) > 30:
            out.append(cur); cur, size = [], 0
        cur.append((i, its)); size += len(its)
    if cur:
        out.append(cur)
    return out

def text_of(batch):
    lines = []
    for i, its in batch:
        lines.append(f"=== Страница {i + 1} ===")
        for it in its:
            lines.append(f"{it['n']}. {'[ЗВУК] ' if it['kind'] == 'sfx' else ''}{it['en']}")
        lines.append("")
    return "\n".join(lines).strip()

rnd = random.Random(20261217)
urls = ["", "127.0.0.1:1234", "http://127.0.0.1:1234/v1", "http://127.0.0.1:1234/v1/", "http://localhost:1234/v1/chat/completions",
        "https://openrouter.ai/api/v1", "https://openrouter.ai/api/v1/models", "http://localhost:11434", "http://localhost:11434/api",
        "  http://10.0.0.5:8080/v2  ", "https://example.com/openai", "example.com/v1/models/"]
words = ["WAIT", "UP!", "BOOM", "IT'S", "GOING", "TO", "RAIN...", "HEY!", "WHAT?!", "NO", "WAY", "«ЭЙ»", "\"ДА\"", "СТОЙ!", "-", "—", "[ЗВУК] БУМ", "**ХЛОП**", "(вздох)", "ок"]
cases = []
for k in range(200):
    pages = []
    n = rnd.randint(1, 40)
    for p in range(rnd.randint(1, 12)):
        its = []
        for _ in range(rnd.choice([0, 0, 1, 2, 3, 4, 6, 9, 14, 31])):
            its.append({"n": n, "kind": rnd.choice(["dialog", "dialog", "sfx"]), "en": " ".join(rnd.choice(words[:11]) for _ in range(rnd.randint(1, 5)))})
            n += 1
        pages.append(its)
    bs = batches(pages)
    want = sorted({it["n"] for its in pages for it in its})
    lines = []
    for x in want:
        r = rnd.random()
        lead = rnd.choice(["", "", " ", "- ", "* ", "• ", "`"])
        num = rnd.choice([f"{x}.", f"{x})", f"{x}:", f"**{x}**.", f"{x} -", f"{x} —"])
        body = " ".join(rnd.choice(words) for _ in range(rnd.randint(0, 4)))
        if r < 0.1:
            continue
        lines.append(f"{lead}{num} {body}")
        if r > 0.95:
            lines.append(f"{x}. повтор")
        if r > 0.9:
            lines.append("просто строка")
    if rnd.random() < 0.3:
        lines.insert(0, f"{n + 5}. лишний номер")
    answer = "\n".join(lines)
    if rnd.random() < 0.3:
        answer = "<think>рассуждаю\n1. не то</think>\n" + answer
    got = ns["numbered"](re.sub(r"<think>.*?</think>", "", answer, flags=re.S | re.I).strip(), set(want))
    cases.append({"pages": pages, "batches": [[i for i, _ in b] for b in bs], "texts": [text_of(b) for b in bs],
                  "answer": answer, "want": want, "got": {str(a): b for a, b in got.items()},
                  "clean": {str(a): clean(b) for a, b in got.items()}})
out = {"system": ns["SYSTEM"], "base": {u: ns["_base"](u) for u in urls}, "cases": cases}
json.dump(out, open(os.path.join(root, "tests/golden/model.json"), "w", encoding="utf-8"), ensure_ascii=False, separators=(",", ":"))
print("cases", len(cases))
