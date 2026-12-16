"""Сквозная проверка: глава узнаётся по картинкам после переноса папки, и проект не теряется,
если главу убрали из списка. Запускает саму программу. e2e_moved.py [папка для проверки]"""
import glob, json, os, shutil, sqlite3, subprocess, sys
D = os.path.dirname(os.path.abspath(__file__)); T = sys.argv[1] if len(sys.argv) > 1 else "/tmp/tbtest"
home = f"{T}/home"
def run(action, shot="x", ms=1600):
    out = subprocess.run([f"{D}/shot.sh", f"{T}/e2e_{shot}.png", action, home, str(ms)], capture_output=True, text=True).stdout
    bad = [l for l in out.splitlines() if "[warn]" in l or "[error]" in l]
    assert not bad, bad
    return out
def recent(): return json.load(open(f"{home}/data/recent.json"))
def entries():
    r = recent(); return r["items"] if isinstance(r, dict) else r
def meta(pid): return dict(sqlite3.connect(f"{home}/data/Проекты/{pid}/project.sqlite").execute("select key,value from meta"))
def hashes(pid): return [h for (h,) in sqlite3.connect(f"{home}/data/Проекты/{pid}/project.sqlite").execute("select hash from pages order by idx")]

subprocess.run(["python3", f"{D}/make_test_data.py", T], check=True, stdout=subprocess.DEVNULL)
old = f"{T}/Комиксы/Глава 12 · Дождь"; new = f"{T}/Комиксы/Архив/Дождь (перенос)"
# 1. Открыли главу, ушли на стр. 3: отпечатки всех страниц посчитаны
run("zoom", ms=2200)
e = entries()[0]; pid = e["id"]; assert e["path"] == old, e
hs = hashes(pid); assert len(hs) == 12 and all(h and len(h) == 20 for h in hs), "отпечатки не посчитаны"
assert int(meta(pid)["page"]) == 2
# 2. Папку перенесли и переименовали, один файл переименовали, один добавили
os.makedirs(os.path.dirname(new)); shutil.move(old, new)
names = sorted(os.listdir(new)); os.rename(f"{new}/{names[0]}", f"{new}/000 обложка.png")
shutil.copy(glob.glob(f"{T}/Комиксы/Глава 11*/*")[0], f"{new}/zz лишняя.png")
# 3. Открываем новую папку: программа спрашивает (снимок окна), «Нет» — заводит новую главу
run("openpath=" + new, shot="relink")
assert all(x["path"] != new for x in entries()), "глава открылась без вопроса"
run("movedno=" + new)
e2 = entries()[0]; assert e2["path"] == new and e2["id"] != pid, "«Нет, это новая глава» не завела новую"
# убираем её и её проект, чтобы спросить ещё раз
shutil.rmtree(f"{home}/data/Проекты/{e2['id']}")
r = recent(); items = r["items"] if isinstance(r, dict) else r; items[:] = [x for x in items if x["id"] != e2["id"]]
json.dump(r, open(f"{home}/data/recent.json", "w"), ensure_ascii=False)
# 4. «Продолжить с ней»: тот же проект, новая папка, та же страница
run("movedyes=" + new, shot="continued")
e3 = entries()[0]; assert e3["id"] == pid and e3["path"] == new, e3
assert sum(1 for x in entries() if x["id"] == pid) == 1
m = meta(pid); assert m["folder"] == new and int(m["page"]) == 2, m
assert len(hashes(pid)) == 13
# 5. Главу убрали из списка, потом открыли ту же папку: проект тот же, без вопроса
r = recent(); items = r["items"] if isinstance(r, dict) else r; items[:] = [x for x in items if x["id"] != pid]
json.dump(r, open(f"{home}/data/recent.json", "w"), ensure_ascii=False)
run("openpath=" + new)
e4 = entries()[0]; assert e4["id"] == pid and e4["path"] == new, e4
print("перенос главы: все проверки прошли")
