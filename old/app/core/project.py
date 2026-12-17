"""Проект главы: страницы, найденный текст, перевод, чистка, вставка, сохранение."""
from __future__ import annotations

import hashlib
import json
import os
import re
import math
import shutil
import time
from pathlib import Path

import cv2
import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageOps

from . import analyze, clean, comfy, models, paths, psd, typeset, watermark

EXTS = (".png", ".jpg", ".jpeg", ".webp", ".bmp")
VERSION = 1
ALGO = 26  # меняется, когда меняется чистка или вставка: старые готовые страницы считаются устаревшими


def natural_key(name: str):
    return [int(t) if t.isdigit() else t.lower() for t in re.split(r"(\d+)", name)]


def load_rgb(path: Path) -> np.ndarray:
    img = Image.open(path)
    img = ImageOps.exif_transpose(img)
    if img.mode in ("RGBA", "LA", "P"):
        img = img.convert("RGBA")
        bgd = Image.new("RGBA", img.size, (255, 255, 255, 255))
        img = Image.alpha_composite(bgd, img)
    return np.asarray(img.convert("RGB")).copy()


def save_json(path: Path, data) -> None:
    tmp = path.with_suffix(path.suffix + ".tmp")
    tmp.write_text(json.dumps(data, ensure_ascii=False, indent=1), encoding="utf-8")
    tmp.replace(path)


def save_img(img, path: Path, **kw) -> None:
    """Картинку — во временный файл, потом подменить целиком. Окно программы показывает эти файлы и могло
    прочитать недописанный PNG: страница на миг пропадала или мигала."""
    path = Path(path)
    tmp = path.with_name(path.stem + ".tmp" + path.suffix)
    (Image.fromarray(img) if isinstance(img, np.ndarray) else img).save(tmp, **kw)
    for k in range(25):
        try:
            tmp.replace(path)
            return
        except PermissionError:          # Windows: файл как раз читают — подождать миг
            time.sleep(0.02)
    shutil.copyfile(tmp, path)
    tmp.unlink(missing_ok=True)


class Cancelled(Exception):
    pass


def dash_only(text) -> bool:
    """Вместо текста поставлен один прочерк («-», «—», «–»)."""
    t = str(text or "").strip()
    return bool(t) and all(c in "-—–−" for c in t)


class Project:
    def __init__(self, root: Path, src: str):
        self.root = Path(root)
        self.src = Path(src)
        if not self.src.is_dir():
            raise FileNotFoundError(f"Папка не найдена: {src}")
        key = self.src.name + "_" + hashlib.md5(str(self.src).lower().encode("utf-8")).hexdigest()[:6]
        self.key = key
        self.dir = paths.projects(self.root) / key
        self.dir.mkdir(parents=True, exist_ok=True)
        import threading
        self._lock = threading.RLock()
        self._live = None          # страница, открытая для быстрой правки: чистая картинка и слои фраз в памяти
        self._timer = None
        self._undo, self._redo, self._ulast = [], [], None     # отмена и повтор правок (Ctrl+Z / Ctrl+Y)
        self._place_outputs()
        self.file = self.dir / "project.json"
        if self.file.is_file():
            self.data = json.loads(self.file.read_text(encoding="utf-8"))
            # прочерк вместо английского текста = «эту фразу не трогать и на перевод не отправлять»
            for p_ in self.data.get("pages", []):
                for it in p_.get("items", []):
                    if dash_only(it.get("en")):
                        it["kind"] = "skip"
        else:
            self.data = {"version": VERSION, "src": str(self.src), "pages": [],
                         "fonts": {"dialog": "", "sfx": ""},
                         "opts": {"fast": True, "free_space": False, "psd_original": False, "per_part": 10}}
        self.data.setdefault("opts", {}).setdefault("per_part", 10)
        self._renumber_outputs()

    # ------------------------------------------------------------------ общее
    def save(self) -> None:
        save_json(self.file, self.data)

    def files(self) -> list[str]:
        fs = [f for f in os.listdir(self.src)
              if f.lower().endswith(EXTS) and (self.src / f).is_file()]
        return sorted(fs, key=natural_key)

    def changed(self) -> bool:
        """Картинки в папке не совпадают с тем, что уже разобрано (заменили, добавили, удалили)."""
        if not self.data.get("pages"):
            return False
        try:
            cur = {}
            for f in self.files():
                st = (self.src / f).stat()
                cur[f] = f"{st.st_size}:{int(st.st_mtime)}"
        except OSError:
            return False
        return cur != {p["file"]: p.get("sig") for p in self.data["pages"]}

    def page(self, i: int) -> dict:
        return self.data["pages"][i]

    def font(self, kind: str) -> str:
        d, s = typeset.default_fonts()
        p = self.data["fonts"].get("sfx" if kind == "sfx" else "dialog") or ""
        if p and os.path.isfile(p):
            return p
        return s if kind == "sfx" else d

    def item_font(self, it: dict) -> str:
        """Шрифт фразы: свой, если он задан и файл на месте, иначе общий шрифт комикса."""
        p = it.get("font") or ""
        if p and os.path.isfile(p):
            return p
        return self.font(it["kind"])

    def numbered_dir(self) -> Path:
        return self.numbered

    def out_name(self, page: dict) -> str:
        """Имя готовой страницы без расширения: её номер по порядку в главе — 1, 2, 3…"""
        for k, p_ in enumerate(self.data.get("pages", [])):
            if p_ is page:
                return str(k + 1)
        return Path(page["file"]).stem

    def _renumber_outputs(self) -> None:
        """Готовые страницы называются по порядку: 1.png, 2.png, 3.png… (и такие же .psd).

        Раньше они назывались как оригиналы, а после добавления страниц в папку номера сдвигаются —
        уже лежащие файлы переименовываем. Сначала всё во временные имена, чтобы 2 → 3 не затёрло старую 3."""
        pages = self.data.get("pages", [])
        plan = []
        for k, page in enumerate(pages):
            legacy = not self.data.get("out_numbered")           # старый проект: файлы названы как оригиналы
            old, new = page.get("out") or (Path(page["file"]).stem if legacy else ""), str(k + 1)
            if old and old != new:
                for ext in (".png", ".psd"):
                    if (self.out / (old + ext)).is_file():
                        plan.append((old + ext, new + ext))
        try:
            tmp = []
            for j, (a, b) in enumerate(plan):
                t = self.out / f"__transbik_{j}.tmp"
                os.replace(self.out / a, t)
                tmp.append((t, b))
            for t, b in tmp:
                os.replace(t, self.out / b)
        except OSError:
            import traceback
            traceback.print_exc()
            return
        changed = not self.data.get("out_numbered") and bool(pages)
        if pages:
            self.data["out_numbered"] = True
        for k, page in enumerate(pages):
            if page.get("out") != str(k + 1):
                page["out"] = str(k + 1)
                changed = True
        if changed and pages:
            try:
                self.save()
            except Exception:
                pass

    def _place_outputs(self) -> None:
        """Готовые страницы и страницы с номерами лежат рядом с оригиналами: <папка главы>/Transbik/…
        Раньше они лежали в папке программы — уже сделанное переносим на новое место."""
        old_out = self.root / "Готово" / self.src.name
        old_num = self.dir / "Страницы с номерами"
        base = self.src / "Transbik"
        self.out, self.numbered = base / "Готово", base / "С номерами"
        try:
            base.mkdir(exist_ok=True)
            probe = base / ".проверка"
            probe.write_text("", encoding="utf-8")
            probe.unlink()
        except OSError:
            # в папку главы писать нельзя (диск только для чтения) — работаем по-старому
            self.out, self.numbered = old_out, old_num
            return
        for old, new, attr in ((old_out, self.out, "out"), (old_num, self.numbered, "numbered")):
            if not old.is_dir() or new.exists():
                continue
            try:
                os.rename(old, new)          # тот же диск: перенос мгновенный
            except OSError:
                setattr(self, attr, old)     # другой диск: большие файлы не копируем, остаёмся на старом месте

    # ------------------------------------------------------------------ шаг 1
    def detect_all(self, progress, cancelled) -> None:
        files = self.files()
        if not files:
            raise FileNotFoundError("В папке нет картинок (png, jpg, webp)")
        models.load(self.root)
        self.forget_history()
        old = {p["file"]: p for p in self.data.get("pages", [])}
        pages = []
        n = 0
        nd = self.numbered_dir()
        if nd.exists():
            shutil.rmtree(nd, ignore_errors=True)
        nd.mkdir(parents=True, exist_ok=True)
        for k, f in enumerate(files):
            if cancelled():
                raise Cancelled()
            progress(k, len(files), f"Ищу текст: {f}")
            path = self.src / f
            st = path.stat()
            sig = f"{st.st_size}:{int(st.st_mtime)}"
            prev = old.get(f)
            if prev and prev.get("sig") == sig and prev.get("detected"):
                page = prev
            else:
                img = load_rgb(path)
                H, W = img.shape[:2]
                boxes = models.reading_order(models.detect(img), W, H)
                items = []
                for b in boxes:
                    x0, y0, x1, y1 = clean.expand(b, 2, W, H)
                    rec = models.recognize(img[y0:y1, x0:x1])
                    text = rec["text"]
                    if not text or not any(c.isalnum() for c in text):
                        continue
                    simple = clean.is_simple(img, b)  # b содержит cls
                    words = text.split()
                    is_sfx = (rec["orient"] != "h") or (b["cls"] == "text_free" and not simple
                                                        and len(words) <= 2 and len(text) <= 14)
                    if is_sfx and self.data["opts"].get("no_sfx"):
                        continue                 # «Не искать звуки»
                    items.append({"bbox": [b["x"], b["y"], b["w"], b["h"]], "cls": b["cls"],
                                  "kind": "sfx" if is_sfx else "dialog", "en": text, "ru": "",
                                  "orient": rec["orient"], "simple": bool(simple),
                                  "score": round(rec["score"], 2)})
                page = {"file": f, "sig": sig, "w": W, "h": H, "items": items, "detected": True}
                if prev and prev.get("out"):
                    page["out"] = prev["out"]      # под каким номером лежит её прежняя готовая страница
            pages.append(page)
        # Номера: у уже известных фраз не меняем (перевод и ответы ChatGPT привязаны к ним),
        # новым даём следующие по порядку.
        used = {it["n"] for p in pages for it in p["items"] if it.get("n")}
        fresh_all = not any(p is old.get(p["file"]) for p in pages)
        if fresh_all:
            used = set()
            for p in pages:
                for it in p["items"]:
                    it.pop("n", None)
        nxt = max(used, default=0)
        for p in pages:
            for it in p["items"]:
                if not it.get("n"):
                    nxt += 1
                    it["n"] = nxt
        n = sum(len(p["items"]) for p in pages)
        for p in pages:
            self._write_numbered(p)
        self.data["pages"] = pages
        self._renumber_outputs()      # порядок страниц мог измениться — готовые файлы получают новые номера
        self.save()
        models.unload()
        progress(len(files), len(files), f"Готово: {n} фраз на {len(files)} стр.")

    def _write_numbered(self, page: dict) -> None:
        img = Image.fromarray(load_rgb(self.src / page["file"]))
        s = min(1.0, 1800.0 / max(img.size))
        if s < 1.0:
            img = img.resize((max(1, int(img.width * s)), max(1, int(img.height * s))), Image.LANCZOS)
        d = ImageDraw.Draw(img)
        fs = max(16, int(min(img.size) * 0.022))
        try:
            font = ImageFont.load_default(size=fs)
        except TypeError:
            font = ImageFont.load_default()
        for it in page["items"]:
            if it.get("kind") == "skip":
                continue
            x, y, w, h = [v * s for v in it["bbox"]]
            d.rectangle([x, y, x + w, y + h], outline=(255, 0, 60), width=max(2, fs // 9))
            label = str(it["n"])
            tb = d.textbbox((0, 0), label, font=font)
            tw, th = tb[2] - tb[0] + fs * 0.5, tb[3] - tb[1] + fs * 0.4
            bx = max(0, min(img.width - tw, x - tw * 0.5))
            by = max(0, min(img.height - th, y - th * 0.6))
            d.rounded_rectangle([bx, by, bx + tw, by + th], radius=th / 2, fill=(255, 0, 60), outline=(255, 255, 255), width=2)
            d.text((bx + tw / 2, by + th / 2), label, font=font, fill=(255, 255, 255), anchor="mm")
        stem = Path(page["file"]).stem
        self.numbered_dir().mkdir(parents=True, exist_ok=True)
        save_img(img, self.numbered_dir() / f"{stem}.jpg", quality=86)

    def add_item(self, i: int, bbox: list[float], kind: str = "dialog") -> dict:
        """Добавить фразу вручную по рамке, которую нарисовал пользователь (если программа её не нашла)."""
        page = self.page(i)
        img = load_rgb(self.src / page["file"])
        H, W = img.shape[:2]
        x, y, w, h = [int(round(v)) for v in bbox]
        x, y = max(0, min(W - 2, x)), max(0, min(H - 2, y))
        w, h = max(8, min(W - x, w)), max(8, min(H - y, h))
        models.load(self.root)
        try:
            rec = models.recognize(img[y:y + h, x:x + w])
        finally:
            models.unload()
        b = {"x": x, "y": y, "w": w, "h": h, "cls": "text_free"}
        top = max((it["n"] for p in self.data["pages"] for it in p["items"]), default=0)
        it = {"bbox": [x, y, w, h], "cls": "text_free", "kind": kind if kind in ("dialog", "sfx") else "dialog",
              "en": rec["text"] or "?", "ru": "", "orient": rec["orient"], "simple": bool(clean.is_simple(img, b)),
              "score": round(rec["score"], 2), "n": top + 1, "manual": True}
        page["items"].append(it)
        page["detected"] = True
        self.save()
        self._write_numbered(page)
        return it

    def remove_item(self, i: int, index: int) -> dict:
        """Убрать фразу со страницы (из меню правой кнопки). Отменяется Ctrl+Z."""
        page = self.page(i)
        it = page["items"].pop(index)
        self.save()
        self._write_numbered(page)
        return it

    def paste_item(self, src: int, index: int, dst: int) -> dict:
        """Копия фразы со всем оформлением (Ctrl+C / Ctrl+V) — на ту же или другую страницу.
        Вид и размер берутся у исходной фразы, под копией ничего не стирается."""
        import copy as _copy
        page = self.page(src)
        it = page["items"][index]
        if it.get("fixed"):
            fixed = _copy.deepcopy(it["fixed"])
            bx = it["bbox"]
            cx, cy = bx[0] + bx[2] / 2.0, bx[1] + bx[3] / 2.0
        else:
            if not (it.get("ru") and it["ru"] != "-" and it["kind"] != "skip") or not self._clean_valid(page):
                raise ValueError("Эта фраза ещё не вставлена на страницу — сначала нажми «Старт» на её странице")
            orig = load_rgb(self.src / page["file"])
            cleaned = load_rgb(self.dir / "clean" / f"{Path(page['file']).stem}.png")
            pre = {}
            probe = _copy.deepcopy(it)
            self._typeset_item(page, probe, orig, cleaned, np.zeros(orig.shape[:2], bool), pre=pre)
            x0, y0, geom, st = pre[probe["n"]]["v"][:4]
            fixed = json.loads(json.dumps({"geom": geom, "st": st}, default=lambda v: v.item() if hasattr(v, "item") else str(v)))
            cx, cy = x0 + geom["cx"], y0 + geom["cy"]
            rb = probe.get("rbox")
            if rb and abs(float(geom.get("angle", 0))) < 10 and not geom.get("vertical"):
                # в пузыре текст вписан по форме пузыря: копии даём рамку того, как фраза вышла на странице
                a_ = probe.get("adj") or {}
                k_ = float(a_.get("scale", 1) or 1)
                fixed["geom"].update(w=rb[2] / k_, h=rb[3] / k_)
                fixed["geom"].pop("max_w", None)
                fixed["geom"].pop("max_h", None)
                cx = rb[0] + rb[2] / 2.0 - float(a_.get("dx", 0))
                cy = rb[1] + rb[3] / 2.0 - float(a_.get("dy", 0))
        g = fixed["geom"]
        w, h = max(8.0, float(g["w"])), max(8.0, float(g["h"]))
        dpage = self.page(dst)
        if dst == src:                 # на той же странице — чуть ниже и правее, чтобы копию было видно
            step = max(20.0, 0.35 * min(w, h))
            cx, cy = cx + step, cy + step
        try:
            from PIL import Image as _I
            with _I.open(self.src / dpage["file"]) as im:
                W, H = im.size
            cx, cy = max(w / 2, min(W - w / 2, cx)), max(h / 2, min(H - h / 2, cy))
        except Exception:
            pass
        top = max((o["n"] for p in self.data["pages"] for o in p["items"]), default=0)
        new = {k: _copy.deepcopy(it[k]) for k in ("kind", "en", "ru", "adj", "fx", "stroke", "color", "align",
                                                  "font", "bold", "orient", "cls") if k in it}
        new.update(bbox=[int(round(cx - w / 2)), int(round(cy - h / 2)), int(round(w)), int(round(h))], n=top + 1,
                   copy=True, manual=True, fixed=fixed, simple=False, score=1.0)
        if new.get("adj"):
            new["adj"].pop("persp", None)        # углы перспективы привязаны к месту на странице
        dpage["items"].append(new)
        dpage["detected"] = True
        self.save()
        self._write_numbered(dpage)
        return new

    def set_bbox(self, i: int, index: int, bbox: list[float]) -> dict:
        """Пользователь поправил рамку фразы (программа захватила текст не целиком): запоминаем новую рамку
        и заново читаем текст в ней."""
        page = self.page(i)
        it = page["items"][index]
        img = load_rgb(self.src / page["file"])
        H, W = img.shape[:2]
        x, y, w, h = [int(round(v)) for v in bbox]
        x, y = max(0, min(W - 8, x)), max(0, min(H - 8, y))
        w, h = max(8, min(W - x, w)), max(8, min(H - y, h))
        it["bbox"] = [x, y, w, h]
        it["moved"] = True
        it.pop("ebox", None)
        b = {"x": x, "y": y, "w": w, "h": h, "cls": it.get("cls")}
        it["simple"] = bool(clean.is_simple(img, b))
        try:
            models.load(self.root)
            try:
                rec = models.recognize(img[y:y + h, x:x + w])
            finally:
                models.unload()
            if rec["text"] and any(c.isalnum() for c in rec["text"]):
                it["en"] = rec["text"]
                it["orient"] = rec["orient"]
                it["score"] = round(rec["score"], 2)
        except Exception:
            import traceback
            traceback.print_exc()   # текст не перечитался — рамка всё равно сохранена, текст можно поправить руками
        self.save()
        self._write_numbered(page)
        return it

    def refresh_numbered(self, i: int) -> None:
        self._write_numbered(self.page(i))

    # ------------------------------------------------------------------ шаг 2-3
    def parts(self) -> list[list[int]]:
        per = max(1, int(self.data["opts"].get("per_part", 10)))
        idx = [i for i, p in enumerate(self.data["pages"]) if any(it["kind"] != "skip" for it in p["items"])]
        return [idx[i:i + per] for i in range(0, len(idx), per)]

    @staticmethod
    def _num_ranges(nums: list[int]) -> str:
        """«37–52, 480»: номера фраз коротко, но без пропусков — добавленные вручную фразы имеют большие номера."""
        out, a, b = [], None, None
        for n in sorted(set(nums)):
            if a is not None and n == b + 1:
                b = n
                continue
            if a is not None:
                out.append(str(a) if a == b else f"{a}–{b}")
            a = b = n
        if a is not None:
            out.append(str(a) if a == b else f"{a}–{b}")
        return ", ".join(out)

    def export_text(self, part: int, only_missing: bool = False) -> dict:
        """Текст для ChatGPT. only_missing — только фразы, у которых ещё нет перевода (со всех страниц сразу)."""
        want = (lambda it: it["kind"] != "skip" and not it.get("ru")) if only_missing else (lambda it: it["kind"] != "skip")
        if only_missing:
            pages = [i for i, p in enumerate(self.data["pages"]) if any(want(it) for it in p["items"])]
            parts = [pages] if pages else []
            part = 0
        else:
            parts = self.parts()
        if not parts:
            return {"text": "", "files": [], "count": 0, "parts": 0}
        part = max(0, min(part, len(parts) - 1))
        nums = [it["n"] for i in parts[part] for it in self.page(i)["items"] if want(it)]
        head = PROMPT_HEAD.strip()
        if nums:
            head += (f"\n\nВ этом сообщении {len(nums)} фраз с номерами: {self._num_ranges(nums)}. "
                     f"В ответе должны быть ровно эти номера, все до одного: "
                     f"не начинай нумерацию заново с 1, не меняй номера и не пропускай фразы, даже если номер идёт не по порядку.")
        lines = [head, ""]
        files, count = [], 0
        for i in parts[part]:
            p = self.page(i)
            stem = Path(p["file"]).stem
            files.append(f"{stem}.jpg")
            lines.append(f"=== Страница {i + 1} (картинка {stem}.jpg) ===")
            for it in p["items"]:
                if not want(it):
                    continue
                tag = "[ЗВУК] " if it["kind"] == "sfx" else ""
                lines.append(f"{it['n']}. {tag}{it['en']}")
                count += 1
            lines.append("")
        return {"text": "\n".join(lines), "files": files, "count": count, "parts": len(parts), "part": part,
                "pages": [i + 1 for i in parts[part]]}

    def import_text(self, text: str) -> dict:
        got = parse_answer(text, [it["n"] for p in self.data["pages"] for it in p["items"] if it["kind"] != "skip"])
        matched, missing, replaced = 0, [], []
        pairs: list[tuple[int, int]] = []
        undo: dict[str, str] = {}
        for p in self.data["pages"]:
            for it in p["items"]:
                if it["kind"] == "skip":
                    continue
                t = got.get(it["n"])
                if t is None:
                    if not it.get("ru"):
                        missing.append(it["n"])
                    continue
                t = re.sub(r"^\[(ЗВУК|SFX|звук)\]\s*", "", t).strip().strip("*").strip()
                if len(t) >= 2 and t[0] in "«\"“" and t[-1] in "»\"”" and t.count(t[0]) == 1:
                    t = t[1:-1].strip()
                if t in ("-", "—", "–", "") or t.upper() in ("ПРОПУСК", "ПРОПУЩЕНО") or re.fullmatch(r"[\[\(<].*[\]\)>]", t):
                    t = "-"  # «-», «[Пропущено]» и т. п. — фразу не трогаем
                if t != "-" and it["kind"] != "sfx":
                    pairs.append((len(it["en"]), len(t)))
                prev = it.get("ru", "")
                if prev != t:
                    undo[str(it["n"])] = prev
                    if prev and prev != "-":
                        replaced.append(it["n"])
                it["ru"] = t
                matched += 1
        self.data["undo"] = undo
        self.save()
        # перевод обычно близок по длине к оригиналу; если у многих фраз длина совсем другая,
        # значит, строки попали не на свои номера
        odd = sum(1 for a, b in pairs if a >= 4 and not (0.3 <= b / a <= 3.0))
        suspicious = len(pairs) >= 3 and odd >= max(2, 0.3 * len(pairs))
        known = {it["n"] for p in self.data["pages"] for it in p["items"]}
        unknown = sorted(n for n in got if n not in known)
        return {"matched": matched, "missing": missing, "got": len(got), "replaced": replaced,
                "suspicious": suspicious, "unknown": unknown}

    def translate_model(self, cfg: dict, progress, cancelled, only_missing: bool = True) -> dict:
        """Перевести фразы моделью по адресу (LM Studio и т. п.) и сразу разложить перевод по номерам.

        Страницы отправляются пачками примерно по 30 фраз: фразы одной страницы всегда вместе, чтобы
        модель видела разговор целиком. Фразы, которые модель пропустила, спрашиваем ещё раз."""
        from . import translate
        want = (lambda it: it["kind"] != "skip" and it.get("en") and (not only_missing or not it.get("ru")))
        batches, cur, size = [], [], 0
        for i, p in enumerate(self.data["pages"]):
            its = [it for it in p["items"] if want(it)]
            if not its:
                continue
            if cur and size + len(its) > 30:
                batches.append(cur)
                cur, size = [], 0
            cur.append((i, its))
            size += len(its)
        if cur:
            batches.append(cur)
        total = sum(len(its) for b in batches for _, its in b)
        if not total:
            return {"matched": 0, "total": 0, "missing": []}
        prev = {str(it["n"]): it.get("ru", "") for b in batches for _, its in b for it in its}
        done, missing = 0, []

        def text_of(batch):
            lines = []
            for i, its in batch:
                lines.append(f"=== Страница {i + 1} ===")
                for it in its:
                    lines.append(f"{it['n']}. {'[ЗВУК] ' if it['kind'] == 'sfx' else ''}{it['en']}")
                lines.append("")
            return "\n".join(lines).strip()

        for k, batch in enumerate(batches):
            if cancelled():
                raise Cancelled()
            items = [it for _, its in batch for it in its]
            progress(done, total, f"Перевожу моделью: часть {k + 1} из {len(batches)} ({len(items)} фраз). "
                                  f"Локальная модель может думать несколько минут")
            nums = {it["n"] for it in items}
            got = translate.numbered(translate.ask(cfg, text_of(batch), len(items)), nums)
            lost = [it for it in items if it["n"] not in got]
            if lost and len(lost) < len(items) and not cancelled():
                # часть номеров модель пропустила — спрашиваем только их, с той же страницей для контекста
                again = [(i, [it for it in its if it["n"] not in got]) for i, its in batch]
                again = [(i, its) for i, its in again if its]
                got.update(translate.numbered(translate.ask(cfg, text_of(again), len(lost)), {it["n"] for it in lost}))
            if not got:
                raise translate.TranslateError("Модель ответила не списком «номер. перевод». Попробуй другую модель "
                                               "или нажми ещё раз.")
            for it in items:
                t = got.get(it["n"])
                if t is None:
                    missing.append(it["n"])
                    continue
                t = re.sub(r"^\[(ЗВУК|SFX|звук)\]\s*", "", t).strip().strip("*").strip()
                if len(t) >= 2 and t[0] in "«\"“" and t[-1] in "»\"”" and t.count(t[0]) == 1:
                    t = t[1:-1].strip()
                if t in ("-", "—", "–", ""):
                    t = "-"
                it["ru"] = t
            done += len(items)
            self.save()
        self.data["undo"] = {n: r for n, r in prev.items()}       # «Отменить вставку» вернёт прежний перевод
        self.save()
        progress(total, total, f"Переведено моделью: {total - len(missing)} из {total}")
        return {"matched": total - len(missing), "total": total, "missing": missing}

    def undo_import(self) -> int:
        undo = self.data.get("undo") or {}
        k = 0
        for p in self.data["pages"]:
            for it in p["items"]:
                if str(it["n"]) in undo:
                    it["ru"] = undo[str(it["n"])]
                    k += 1
        self.data["undo"] = {}
        self.save()
        return k

    def stats(self) -> dict:
        total = done = 0
        for p in self.data["pages"]:
            for it in p["items"]:
                if it["kind"] == "skip":
                    continue
                total += 1
                if it.get("ru"):
                    done += 1
        return {"total": total, "translated": done}

    # ------------------------------------------------------------------ шаг 4
    def render_sig(self, page: dict) -> str:
        """Отпечаток того, от чего зависит готовая страница: перевод, типы фраз, шрифты, настройки."""
        o = self.data["opts"]
        key = [ALGO, [(it["n"], it["kind"], it.get("ru", ""), it.get("adj"), it.get("stroke"), it.get("color"), it.get("align"))
                      + ((it["bbox"],) if it.get("moved") else ()) + ((it["font"],) if it.get("font") else ())
                      + ((("bold", it["bold"]),) if "bold" in it else ())
                      + ((("fx", it["fx"]),) if it.get("fx") else ())
                      + ((("hide", True),) if it.get("hide") else ())
                      + ((("emask", it["emask"]),) if it.get("emask") else ())
                      for it in page["items"]],
               page.get("sig"),
               self.font("dialog"), self.font("sfx"), o.get("fast"), o.get("free_space"), o.get("psd_original")]
        if page.get("brush"):
            key.append(page["brush"])
        if page.get("layers"):              # картинки, группы и порядок слоёв мастерской
            key.append(("layers", page["layers"]))
        if watermark.sig():
            key.append(("wm", watermark.sig()))
        return hashlib.md5(json.dumps(key, ensure_ascii=False).encode("utf-8")).hexdigest()

    def needs_render(self, page: dict) -> bool:
        return bool(self._active(page)) and (not page.get("done") or bool(page.get("error"))
                                             or page.get("rsig") != self.render_sig(page))

    def _active(self, page: dict) -> list[dict]:
        return [it for it in page["items"] if it["kind"] != "skip" and it.get("ru") and it["ru"] != "-"]

    def clean_page(self, i: int, ctx: dict) -> tuple[np.ndarray, np.ndarray]:
        """Вернуть (оригинал, чистая страница). Кэширует результат."""
        page = self.page(i)
        path = self.src / page["file"]
        stem = Path(page["file"]).stem
        orig = load_rgb(path)
        act = self._active(page)
        fast = bool(self.data["opts"].get("fast", True))
        cdir = self.dir / "clean"
        cdir.mkdir(exist_ok=True)
        sig = self._clean_sig(page)
        cfile, sfile = cdir / f"{stem}.png", cdir / f"{stem}.sig"
        if not ctx.get("force") and cfile.is_file() and sfile.is_file() and sfile.read_text() == sig:
            return orig, load_rgb(cfile)
        out, hard = self._plan_clean(page, orig, act, fast)
        if hard:
            qwen = self._qwen(page, path, orig, [b for _, b in hard], ctx)
            others = [dict(zip(("x", "y", "w", "h"), o["bbox"])) for o in page["items"]
                      if all(o is not h for h, _ in hard) and not o.get("copy")]
            eboxes = clean.paste_regions(orig, qwen, [b for _, b in hard], out, others)
            for (it, _), eb in zip(hard, eboxes):
                it["cleaned"] = "qwen"
                it["ebox"] = eb
        save_img(out, cfile, compress_level=3)
        sfile.write_text(sig)
        return orig, out

    def _plan_clean(self, page: dict, orig: np.ndarray, act: list[dict], fast: bool) -> tuple[np.ndarray, list]:
        """Простые пузыри залить сразу, остальные фразы — список для Qwen: [(фраза, рамка), …]."""
        out = orig.copy()
        hard = []
        for it in act:
            if it.get("copy"):          # копия фразы стоит на чистом месте — под ней стирать нечего
                continue
            b = dict(zip(("x", "y", "w", "h"), it["bbox"]))
            b["cls"] = it.get("cls")
            it.pop("ebox", None)
            b["others"] = [dict(zip(("x", "y", "w", "h"), o["bbox"])) for o in page["items"]
                           if o is not it and not o.get("copy")]
            ok = False
            b["trust"] = bool(it.get("moved") or it.get("manual"))
            if fast and it.get("simple"):
                keep = out.copy()
                ok = bool(clean.fast_fill(orig, out, b))
                if ok and clean.fast_missed(orig, out, b):
                    # в рамке остались буквы (строка на контуре пузыря или за ним) — эту фразу стирает Qwen
                    out[:] = keep
                    b.pop("ebox", None)
                    ok = False
            if ok:
                it["cleaned"] = "fast"
                if b.get("ebox") and b["ebox"] != it["bbox"]:
                    it["ebox"] = b["ebox"]
            else:
                b["grow"] = it["kind"] == "sfx" or it.get("cls") == "text_free"
                b["trust"] = bool(it.get("moved") or it.get("manual"))
                hard.append((it, b))
        return out, hard

    # ------------------------------------------------------------------ Qwen: несколько кусков за один запуск
    def _crop_key(self, page: dict, crop: tuple, r: int, ctx: dict) -> tuple[str, Path]:
        x, y, w, h = crop
        stem = Path(page["file"]).stem
        key = hashlib.md5(f"{page['sig']}|{x},{y},{w},{h}|{r}|{bool(ctx.get('exported'))}".encode()).hexdigest()[:12]
        name = f"{stem}__{key}"
        return name, self.dir / "qwen" / name / "clean" / f"{name}.png"

    def qwen_wanted(self, i: int) -> bool:
        """Быстрая прикидка без чтения картинок: будет ли этой странице нужен Qwen при «Старт»."""
        page = self.page(i)
        act = self._active(page)
        if not act or self._clean_valid(page):
            return False
        fast = bool(self.data["opts"].get("fast", True))
        return any(not (fast and it.get("simple")) and not it.get("copy") for it in act)

    def qwen_jobs(self, i: int, ctx: dict) -> list[dict]:
        """Куски этой страницы, которые ещё не стёрты Qwen (без побочных эффектов для фраз)."""
        page = self.page(i)
        act = self._active(page)
        if not act or (not ctx.get("force") and self._clean_valid(page)):
            return []
        stem = Path(page["file"]).stem
        qdir = self.dir / "qwen"
        if (not ctx.get("force") and (qdir / stem / "clean" / f"{stem}.png").is_file()
                and (qdir / f"{stem}.sig").is_file() and (qdir / f"{stem}.sig").read_text() == page["sig"]):
            return []
        import copy
        orig = load_rgb(self.src / page["file"])
        fast = bool(self.data["opts"].get("fast", True))
        pc = copy.deepcopy(page)            # прикидка на копии: настоящие фразы не трогаем
        _, hard = self._plan_clean(pc, orig, self._active(pc), fast)
        if not hard or not self.data["opts"].get("qwen_crops", True):
            return []
        H, W = orig.shape[:2]
        full = int((ctx.get("comfy") or {}).get("resolution") or comfy.DEFAULTS["resolution"])
        crops = clean.qwen_crops([b for _, b in hard], W, H, full)
        if crops is None:
            return []                       # эту страницу Qwen стирает целиком — отдельным запуском
        jobs = []
        for crop in crops:
            x, y, w, h = crop
            r = clean.qwen_res(w, h, full)
            name, done = self._crop_key(page, crop, r, ctx)
            if ctx.get("force") or not done.is_file():
                jobs.append({"page": i, "name": name, "done": done, "img": orig[y:y + h, x:x + w].copy(),
                             "w": w, "h": h, "r": r})
        return jobs

    def qwen_batch(self, pages: list[int], progress, cancelled, ctx: dict, need_server) -> None:
        """Мелкие куски с разных страниц складываются в общие листы, и каждый лист Qwen стирает
        за один запуск: так не платим ~25 с за запуск на каждый кусок. Результат раскладывается по
        тем же файлам, что и при стирании по одному, — дальше страницы собираются как обычно."""
        full = int((ctx.get("comfy") or {}).get("resolution") or comfy.DEFAULTS["resolution"])
        jobs = []
        for k, i in enumerate(pages):
            if cancelled():
                raise Cancelled()
            progress(0, len(pages), f"Готовлю куски для Qwen (стр. {i + 1})")
            try:
                jobs += self.qwen_jobs(i, ctx)
            except Exception:
                import traceback
                traceback.print_exc()
        sheets = clean.pack_sheets([(j["w"], j["h"], j["r"]) for j in jobs], full)
        sheets = [s_ for s_ in sheets if len(s_["items"]) > 1]      # одиночные куски — обычным путём
        if not sheets:
            return
        work = self.dir / "qwen"
        sdir = work / "_crops"
        sdir.mkdir(parents=True, exist_ok=True)
        for n, sh in enumerate(sheets):
            if cancelled():
                raise Cancelled()
            canvas = np.full((sh["H"], sh["W"], 3), 255, np.uint8)
            for (idx, x, y, sw, shh) in sh["items"]:
                j = jobs[idx]
                piece = j["img"] if (sw, shh) == (j["w"], j["h"]) else \
                    np.asarray(Image.fromarray(j["img"]).resize((sw, shh), Image.LANCZOS))
                canvas[y:y + shh, x:x + sw] = piece
            name = f"_sheet_{n + 1}_{int(time.time())}"
            src = sdir / f"{name}.png"
            Image.fromarray(canvas).save(src)
            pg_list = sorted({jobs[it[0]]["page"] + 1 for it in sh["items"]})
            label = f"лист {n + 1} из {len(sheets)}: {len(sh['items'])} кусков со стр. {', '.join(map(str, pg_list))}"
            tick = ctx.get("tick")
            t0 = time.time()
            try:
                out = comfy.clean_page(need_server(), src, work, dict(ctx.get("comfy") or {}, resolution=sh["r"]),
                                       ctx.get("exported"), tick=(lambda sec: tick(sec, label)) if tick else None,
                                       cancelled=ctx.get("cancelled"))
            except comfy.ComfyError as e:
                if str(e) == "Остановлено" or "не принял" in str(e):
                    raise
                print(f"Qwen: {label} — не получилось ({e}), куски сотрутся по одному", flush=True)
                continue
            finally:
                try:
                    src.unlink()
                except OSError:
                    pass
            print(f"Qwen: {label}, {sh['W']}x{sh['H']}, {sh['r']}², {time.time() - t0:.0f} с", flush=True)
            res = load_rgb(out)
            if res.shape[:2] != (sh["H"], sh["W"]):
                res = np.asarray(Image.fromarray(res).resize((sh["W"], sh["H"]), Image.LANCZOS))
            for (idx, x, y, sw, shh) in sh["items"]:
                j = jobs[idx]
                piece = res[y:y + shh, x:x + sw]
                if (sw, shh) != (j["w"], j["h"]):
                    piece = np.asarray(Image.fromarray(piece).resize((j["w"], j["h"]), Image.LANCZOS))
                j["done"].parent.mkdir(parents=True, exist_ok=True)
                Image.fromarray(piece).save(j["done"])
                ctx.setdefault("fresh", set()).add(str(j["done"]))
            import shutil
            shutil.rmtree(work / name, ignore_errors=True)

    def _lama_page(self, page: dict, orig: np.ndarray, boxes: list[dict], ctx: dict) -> np.ndarray:
        """Как Qwen, но умной заливкой LaMa: быстрее и без ComfyUI. Стирает буквы (с обводкой) в рамках фраз
        и дорисовывает рисунок под ними. Результат запоминается, пока не поменялись фразы."""
        from . import lama
        stem = Path(page["file"]).stem
        H, W = orig.shape[:2]
        key = hashlib.md5(json.dumps([page["sig"], [[b["x"], b["y"], b["w"], b["h"], bool(b.get("grow"))] for b in boxes]])
                          .encode()).hexdigest()[:12]
        ldir = self.dir / "lama"
        lfile = ldir / f"{stem}__{key}.png"
        if not ctx.get("force") and lfile.is_file():
            return load_rgb(lfile)
        hole = np.zeros((H, W), bool)
        for b in boxes:
            # Буквы часто выходят за найденную рамку. Смотрим шире и берём пятна букв, которые заходят в рамку
            # (целиком, даже их выступающие части); огромные пятна — контур пузыря или рисунок — не берём.
            reach = int(max(8, 0.45 * max(b["w"], b["h"])))
            X0, Y0, X1, Y1 = clean.expand(b, reach, W, H)
            crop = orig[Y0:Y1, X0:X1]
            ix0, iy0 = max(0, b["x"]), max(0, b["y"])
            inner_img = orig[iy0:min(H, b["y"] + b["h"]), ix0:min(W, b["x"] + b["w"])]
            bgc, uni = analyze.bg_info(inner_img) if inner_img.size else (None, 0.0)
            if bgc is not None and uni > 0.55:
                # фон вокруг букв ровный: буквы — всё, что заметно отличается от него (и за рамкой тоже)
                m = (np.sqrt(((crop.astype(np.float32) - bgc) ** 2).sum(axis=-1)) > 60).astype(np.uint8)
            else:
                m = np.zeros(crop.shape[:2], np.uint8)
                m[iy0 - Y0:iy0 - Y0 + inner_img.shape[0], ix0 - X0:ix0 - X0 + inner_img.shape[1]] = \
                    analyze.rough_text_mask(inner_img)
            k = int(max(3, 0.06 * min(b["h"], b["w"]))) | 1
            joined = cv2.dilate(m, np.ones((3, 3), np.uint8))
            n, lab, st, _ = cv2.connectedComponentsWithStats(joined, connectivity=8)
            bx0, by0 = b["x"] - X0, b["y"] - Y0
            bx1, by1 = bx0 + b["w"], by0 + b["h"]
            keep = np.zeros(m.shape, bool)
            in_box = lab[max(0, by0):by1, max(0, bx0):bx1]
            touching = set(np.unique(in_box[in_box > 0]).tolist())
            for c in range(1, n):
                cx, cy, cw, ch = st[c][:4]
                if c not in touching:
                    continue                         # не заходит в рамку — чужое (контур пузыря, соседний текст)
                if cw > 1.5 * b["w"] + 20 and ch > 1.5 * b["h"] + 20:
                    continue                         # больше самой фразы во все стороны — это пузырь или рисунок
                keep |= lab == c
            keep &= m.astype(bool) | (joined.astype(bool) & keep)
            inner = keep[max(0, by0):by1, max(0, bx0):bx1]
            if not keep.any() or (inner.size and inner.mean() > 0.6):
                keep = np.zeros(m.shape, bool)       # букв не видно или они занимают почти всю рамку — заливаем рамку
                keep[max(0, by0):by1, max(0, bx0):bx1] = True
            keep = cv2.dilate(keep.astype(np.uint8), np.ones((k, k), np.uint8)).astype(bool)   # с обводкой и краем
            hole[Y0:Y1, X0:X1] |= keep
        tick = ctx.get("tick")
        if tick:
            tick(0, "умная заливка LaMa")
        out = lama.fill(self.root, orig, hole)
        ldir.mkdir(exist_ok=True)
        for old in ldir.glob(f"{stem}__*.png"):
            old.unlink(missing_ok=True)
        save_img(out, lfile, compress_level=3)
        return out

    def _qwen(self, page: dict, path: Path, orig: np.ndarray, boxes: list[dict], ctx: dict) -> np.ndarray:
        """Страница после Qwen. Если текста поверх рисунка немного, Qwen получает не всю страницу,
        а куски вокруг этих фраз: так в разы быстрее. Каждый кусок запоминается отдельно, поэтому
        новая фраза на странице стоит одного нового куска, а не всей страницы."""
        if ctx.get("cleaner") == "lama":
            return self._lama_page(page, orig, boxes, ctx)
        stem = Path(page["file"]).stem
        qdir = self.dir / "qwen"
        qfile = qdir / stem / "clean" / f"{stem}.png"
        qsig = qdir / f"{stem}.sig"
        force = bool(ctx.get("force"))
        # уже стёртая целиком страница (так работала прошлая версия) подходит для любых фраз
        if not force and qfile.is_file() and qsig.is_file() and qsig.read_text() == page["sig"]:
            return load_rgb(qfile)
        H, W = orig.shape[:2]
        settings = dict(ctx.get("comfy") or {})
        full_res = int(settings.get("resolution") or comfy.DEFAULTS["resolution"])
        crops = clean.qwen_crops(boxes, W, H, full_res) if self.data["opts"].get("qwen_crops", True) else None

        def need_server():
            server = ctx.get("server") or comfy.find_server(ctx.get("comfy_url", ""))
            if not server:
                tick = ctx.get("tick")
                # ComfyUI не запущен — запускаем его сами, в фоне
                server = comfy.start_server(paths.data(self.root), ctx.get("comfy_dir", ""),
                                            tick=(lambda sec: tick(sec, "запускаю ComfyUI")) if tick else None,
                                            cancelled=ctx.get("cancelled"))
            ctx["server"] = server
            return server

        if crops is None:
            tick = ctx.get("tick")
            t0 = time.time()
            out = comfy.clean_page(need_server(), path, qdir, settings, ctx.get("exported"),
                                   tick=(lambda sec: tick(sec, "целиком")) if tick else None, cancelled=ctx.get("cancelled"))
            print(f"Qwen: {page['file']} целиком, {full_res}², {time.time() - t0:.0f} с", flush=True)
            qsig.write_text(page["sig"])
            return load_rgb(out)
        res = orig.copy()
        cdir = qdir / "_crops"
        cdir.mkdir(parents=True, exist_ok=True)
        for k, (x, y, w, h) in enumerate(crops):
            r = clean.qwen_res(w, h, full_res)
            name, done = self._crop_key(page, (x, y, w, h), r, ctx)
            # «стереть заново»: кусок, который только что стёрт в общем листе, второй раз не стираем
            if (force and str(done) not in ctx.get("fresh", ())) or not done.is_file():
                Image.fromarray(orig[y:y + h, x:x + w]).save(cdir / f"{name}.png")
                tick = ctx.get("tick")
                part = f"кусок {k + 1} из {len(crops)}"
                t0 = time.time()
                done = comfy.clean_page(need_server(), cdir / f"{name}.png", qdir, dict(settings, resolution=r),
                                        ctx.get("exported"), tick=(lambda sec, part=part: tick(sec, part)) if tick else None,
                                        cancelled=ctx.get("cancelled"))
                print(f"Qwen: {page['file']} {part} {w}x{h}, {r}², {time.time() - t0:.0f} с", flush=True)
                try:
                    (cdir / f"{name}.png").unlink()
                except OSError:
                    pass
            piece = load_rgb(done)
            if piece.shape[:2] != (h, w):
                piece = np.asarray(Image.fromarray(piece).resize((w, h), Image.LANCZOS))
            res[y:y + h, x:x + w] = piece
        return res

    # ------------------------------------------------------------------ вставка перевода
    def _typeset_item(self, page: dict, it: dict, orig: np.ndarray, cleaned: np.ndarray,
                      taken: np.ndarray, pre: dict | None = None, tkey: str = "") -> tuple[dict, bool]:
        """Нарисовать перевод одной фразы. Возвращает (слой, нужно ли проверить фразу).
        taken — где на странице уже стоит перевод других фраз (сюда же отмечается эта)."""
        H, W = orig.shape[:2]
        warns = []
        # Разбор оригинала (где стояли буквы, их размер, цвет, свободное место) не зависит от ручных правок
        # положения, размера и цвета — при быстрой правке берём его готовым и заново только рисуем текст.
        key = hit = None
        if pre is not None:
            key = json.dumps([it["bbox"], it.get("ebox"), it.get("cleaned"), it.get("cls"), it["kind"], it.get("orient"),
                              it["en"], int(max(len(it["en"].replace(" ", "")), 0.85 * len(typeset.plain(it["ru"]).replace(" ", "")))), tkey])
            hit = pre.get(it["n"])
            if hit and hit["key"] != key:
                hit = None
        if it.get("fixed"):
            # копия фразы (Ctrl+V): вид и размер — как у фразы, с которой копировали, место — своё
            bx = it["bbox"]
            x0, y0 = int(bx[0]), int(bx[1])
            geom = dict(it["fixed"]["geom"], cx=bx[2] / 2.0, cy=bx[3] / 2.0)
            st = dict(it["fixed"]["st"])
            free, shared, centers = None, False, None
            it.pop("warn", None)
        elif hit:
            x0, y0, geom, st, free, shared, centers = hit["v"]
            it.pop("warn", None)
            if hit["warn"]:
                it["warn"] = hit["warn"]
                warns.append(it["n"])
        else:
            use_free = it.get("cleaned") == "fast"  # фон ровный: текст можно вписать по форме места
            # Пузырь чистил Qwen (рядом с буквами было сердечко или тень): перевод всё равно нужно вписать
            # в пузырь, иначе он вылезает за край. Попробуем найти пузырь на чистой странице (см. ниже).
            qwen_bubble = (not use_free) and it.get("cls") == "text_bubble"
            # После Qwen «стёртая область» намного шире самого текста: в неё попадают соседние надписи,
            # сердечки и звуки. Буквы этой фразы ищем только в её собственной рамке.
            b = dict(zip(("x", "y", "w", "h"), (it.get("ebox") or it["bbox"]) if use_free else it["bbox"]))
            pad = int(max(8, 0.12 * min(b["w"], b["h"])))
            if use_free:  # берём блок с запасом, чтобы видеть весь пузырь
                pad = int(max(pad, 0.7 * max(b["w"], b["h"])))
            x0, y0, x1, y1 = clean.expand(b, pad, W, H)
            if use_free and it.get("cls") == "text_bubble":   # пузырь нужен целиком, а не только место у текста
                x0, y0, x1, y1 = clean.bubble_window(cleaned, b, pad)
            oc, cc = orig[y0:y1, x0:x1], cleaned[y0:y1, x0:x1]
            mask = analyze.text_mask_from_clean(oc, cc)
            n_chars = int(max(len(it["en"].replace(" ", "")), 0.85 * len(typeset.plain(it["ru"]).replace(" ", ""))))
            # Цветной текст с обводкой поверх рисунка: стёртое место — это буквы вместе с обводкой.
            # Размер и место считаем по самим буквам, иначе текст выходит крупнее оригинала, а цвета путаются.
            let = None if use_free else analyze.letters(oc, cc, mask)
            lgeom = analyze.geometry(let["mask"], it.get("orient", "h"), n_chars) if let else None
            if lgeom is None and mask.size and float(mask.mean()) > 0.45:
                rough = analyze.rough_text_mask(oc)
                if 0.01 < float(rough.mean()) < 0.45:
                    mask = rough
                    it["warn_clean"] = True
            if use_free:  # буквы ищем только в рамке блока, а не во всём увеличенном куске
                keep = np.zeros_like(mask)
                kx0, ky0 = max(0, b["x"] - 6 - x0), max(0, b["y"] - 6 - y0)
                keep[ky0:b["y"] + b["h"] + 6 - y0, kx0:b["x"] + b["w"] + 6 - x0] = 1
                mask = mask * keep
            if qwen_bubble and lgeom is None and mask.any():
                # Вместе с буквами Qwen стёр сердечко или значок рядом. Место и размер текста считаем только
                # по самим буквам — тёмным на светлом фоне пузыря (или светлым на тёмном), а не по значку.
                try:
                    import cv2
                    oi = oc.astype(np.int16)
                    sat = (oi.max(axis=2) - oi.min(axis=2)) > 70          # цветные пиксели (значок), буквы — серые
                    nb, lab = cv2.connectedComponents(cv2.dilate(mask, np.ones((3, 3), np.uint8)), connectivity=8)
                    keep_m = np.zeros_like(mask)
                    dropped = False
                    for k in range(1, nb):
                        comp = (lab == k) & (mask > 0)
                        nk = int(comp.sum())
                        if nk and float(sat[comp].mean()) >= 0.35:
                            dropped = True       # цветной значок вместе с его тёмным контуром
                        else:
                            keep_m[comp] = 1
                    if dropped and int(keep_m.sum()) >= 40:
                        mask = keep_m
                except Exception:
                    pass
            free = None
            shared = False
            centers = None
            raw_mask = mask                    # до заливки дырок: по нему определяем цвета
            mask = analyze.fill_holes(mask)
            geom = lgeom or analyze.geometry(mask, it.get("orient", "h"), n_chars)
            it.pop("warn", None)
            if geom is None:
                # текст не стёрся — ставим по рамке блока
                nl = max(1, round(b["h"] / max(8.0, b["w"] / max(1, len(it["en"])) * 2.2))) if it.get("orient") == "h" else 1
                ang = {"ccw": 90.0, "cw": -90.0}.get(it.get("orient"), 0.0)
                bw, bh = (b["h"], b["w"]) if ang else (b["w"], b["h"])
                geom = {"angle": ang, "cx": (b["x"] - x0) + b["w"] / 2, "cy": (b["y"] - y0) + b["h"] / 2,
                        "w": bw * 0.92, "h": bh * 0.92, "cap": bh * 0.92 / (nl * 1.25), "spacing": 1.25,
                        "align": "center", "n_lines": nl, "vertical": it.get("orient") == "stack"}
                bgm = float(np.median(oc))
                st = {"fill": "#000000" if bgm > 128 else "#ffffff",
                      "stroke": "#ffffff" if bgm > 128 else "#000000", "stroke_w": max(2.0, geom["cap"] * 0.08)}
                it["warn"] = "Оригинальный текст не стёрся — проверь эту фразу"
                warns.append(it["n"])
            else:
                gmask = None
                if lgeom:
                    st = {"fill": let["fill"], "stroke": let["stroke"], "stroke_w": let["stroke_w"]}
                    gmask, gsw = let["mask"], 0.0          # маска — уже одни буквы, без обводки
                else:
                    # цвет — по маске без залитых дырок: иначе у тонкого шрифта белые дырки в «О» и «Д»
                    # принимаются за цвет букв, а сами буквы — за обводку
                    # ...но не у белых букв с тёмной обводкой на светлом фоне: там «дырка» — вся середина буквы.
                    # Отличие: у обведённых букв середина есть у каждой буквы, у обычного текста дырки
                    # только в части букв («О», «Д», «Р»), а в «Т», «С», «И» их нет.
                    ol = analyze.outlined(raw_mask, mask)
                    st = analyze.style(oc, cc, mask if ol else raw_mask, drop_same=not ol)
                    if not st.get("stroke"):
                        # мелкий текст: светлые буквы с тонким тёмным контуром сливаются в серое пятно
                        thin = analyze.thin_outline(oc, cc, raw_mask, mask)
                        if thin:
                            st = thin
                    gmask, gsw = (mask if ol else raw_mask), (float(st.get("stroke_w") or 0) if st.get("stroke") else 0.0)
                try:      # переход цвета в буквах оригинала (если он есть) повторяем в переводе
                    g = analyze.gradient(oc, gmask, geom.get("angle", 0.0), 0.0)
                    if g and st.get("stroke"):
                        if g.get("ring_varies"):
                            # «обводка» оказалась вторым концом перехода: настоящей обводки у букв нет
                            st = dict(st, stroke=None, stroke_w=0.0)
                        else:
                            g = analyze.gradient(oc, gmask, geom.get("angle", 0.0), gsw)   # цвет — без пикселей обводки
                    elif not g and gsw > 0:
                        g = analyze.gradient(oc, gmask, geom.get("angle", 0.0), gsw)
                except Exception:
                    g = None
                if g:
                    g = {"dir": g["dir"], "stops": g["stops"]}
                    st = dict(st, grad=g)
                    # одноцветная замена (для подсказок и ручной правки) — середина перехода
                    st["fill"] = g["stops"][1]
                if use_free:
                    free = clean.free_map(cc, geom, mask)
                    if free is not None:
                        # чужое место занимать нельзя: ни уже вставленный перевод, ни половину пузыря,
                        # в которой стоит другой блок текста (в сдвоенных пузырях каждому — своя часть)
                        others = [dict(zip(("x", "y", "w", "h"), o.get("ebox") or o["bbox"]))
                                  for o in page["items"] if o is not it and o["kind"] != "skip"]
                        if others:
                            for o in others:   # есть ли в этом же пузыре другой блок текста?
                                sub = free[max(0, o["y"] - y0):max(0, o["y"] + o["h"] - y0),
                                           max(0, o["x"] - x0):max(0, o["x"] + o["w"] - x0)]
                                if sub.size and sub.any():
                                    shared = True
                            own = dict(zip(("x", "y", "w", "h"), it.get("ebox") or it["bbox"]))
                            if shared:
                                part = clean.split_shared(free, x0, y0, own, others)
                                if part is not None:
                                    free, centers = part
                                else:
                                    free = free & clean.cell_mask(free.shape, x0, y0, own, others)
                        free = free & ~taken[y0:y1, x0:x1]
            if free is None and qwen_bubble and abs(geom.get("angle", 0.0)) < 8 and not geom.get("vertical"):
                try:
                    wx0, wy0, wx1, wy1 = clean.bubble_window(cleaned, b, int(max(pad, 0.7 * max(b["w"], b["h"]))))
                    wc = cleaned[wy0:wy1, wx0:wx1]
                    wmask = np.zeros(wc.shape[:2], np.uint8)
                    wmask[y0 - wy0:y0 - wy0 + mask.shape[0], x0 - wx0:x0 - wx0 + mask.shape[1]] = mask
                    wgeom = dict(geom, cx=geom["cx"] + x0 - wx0, cy=geom["cy"] + y0 - wy0)
                    wfree = clean.free_map(wc, wgeom, wmask)
                    if wfree is not None:
                        wf = wfree.astype(bool)
                        area, box_area = int(wf.sum()), max(1.0, geom["w"] * geom["h"])
                        edge = int(wf[0].sum() + wf[-1].sum() + wf[:, 0].sum() + wf[:, -1].sum())
                        icx_, icy_ = int(wgeom["cx"]), int(wgeom["cy"])
                        inside = 0 <= icy_ < wf.shape[0] and 0 <= icx_ < wf.shape[1] and wf[icy_, icx_]
                        # это действительно пузырь: текст внутри, место заметно больше текста, но не «весь кусок страницы»
                        fy_, fx_ = np.nonzero(wf)
                        near = area > 0 and abs(fx_.mean() - wgeom["cx"]) <= 0.45 * max(geom["w"], geom["h"]) \
                            and abs(fy_.mean() - wgeom["cy"]) <= 0.45 * max(geom["w"], geom["h"]) \
                            and (fx_.max() - fx_.min()) <= 3.0 * max(geom["w"], 40) and (fy_.max() - fy_.min()) <= 4.0 * max(geom["h"], 30)
                        if inside and near and box_area * 1.15 <= area <= 0.7 * wf.size and edge <= 0.02 * area:
                            free, geom, x0, y0, x1, y1 = wfree, wgeom, wx0, wy0, wx1, wy1
                            free = free & ~taken[y0:y1, x0:x1]
                except Exception:
                    free = None
            if free is None and abs(geom.get("angle", 0.0)) < 45 and not geom.get("vertical") and not qwen_bubble:
                # (в пузыре, где место не удалось определить, перевод остаётся в ширину оригинала — иначе вылезет за край)
                # Текст поверх рисунка: сколько места вокруг можно занять, если перевод длиннее оригинала.
                # Растём от рамки оригинала, пока не упрёмся в соседний блок текста или в край страницы.
                gcx, gcy = x0 + geom["cx"], y0 + geom["cy"]
                rects = [o["bbox"] for o in page["items"] if o is not it and o["kind"] != "skip"]
                bw0, bh0 = geom["w"] * 1.04 + 2, geom["h"] * 1.08 + 2

                import math as _m
                _a = _m.radians(abs(geom.get("angle", 0.0)))
                _c, _s = _m.cos(_a), _m.sin(_a)

                def hits(w_: float, h_: float) -> set:
                    # у наклонного текста сверяем его «лежачие» габариты на странице
                    w_, h_ = w_ * _c + h_ * _s, w_ * _s + h_ * _c
                    return {k for k, r in enumerate(rects)
                            if gcx - w_ / 2 < r[0] + r[2] and gcx + w_ / 2 > r[0]
                            and gcy - h_ / 2 < r[1] + r[3] and gcy + h_ / 2 > r[1]}

                base = hits(bw0, bh0)
                for f in (1.0, 0.75, 0.5, 0.25):
                    # звук — одно-два слова: ему нужно больше места в ширину, чем реплике
                    # звук не должен становиться крупнее оригинала: ему — лишь небольшой запас в ширину
                    gw = 0.12 if it["kind"] == "sfx" else 0.36
                    w_ = min(geom["w"] * (1.04 + gw * f) + 2, 2 * min(gcx, W - gcx) - 4)
                    # в высоту — не больше двух добавочных строк: звук или короткая надпись не должны разрастаться
                    # (звук растёт только в ширину: лишняя строка сделала бы его вдвое выше оригинала)
                    grow_h = 0.0 if it["kind"] == "sfx" else min(geom["h"] * 0.72, geom["cap"] * 2.9) * f
                    h_ = min(geom["h"] * 1.08 + 2 + grow_h, 2 * min(gcy, H - gcy) - 4)
                    if w_ >= bw0 and h_ >= bh0 and hits(w_, h_) <= base:
                        geom = dict(geom)
                        geom["max_w"], geom["max_h"] = w_, h_
                        break
            if it.pop("warn_clean", None):
                it["warn"] = "Чистка задела не только буквы — проверь эту фразу"
                warns.append(it["n"])
            if pre is not None:
                pre[it["n"]] = {"key": key, "v": (x0, y0, geom, st, free, shared, centers), "warn": it.get("warn")}
        # обводка, заданная вручную, важнее найденной автоматически
        ms = it.get("stroke")
        if ms:
            st = dict(st)
            if ms.get("on"):
                st.update(stroke=ms.get("color") or "#ffffff", stroke_w=float(ms.get("w") or 3), stroke_manual=True)
            else:
                st.update(stroke=None, stroke_w=0.0)
        if it.get("align") in ("left", "center", "right"):   # выравнивание, заданное вручную
            geom = dict(geom)
            geom["align"] = it["align"]
        if it.get("color"):   # цвет текста, заданный вручную, важнее найденного автоматически
            st = dict(st)
            st["fill"] = it["color"]
            st.pop("grad", None)
        font = self.item_font(it)
        if any(c.isalpha() for c in it["en"]):
            # распознавание иногда путает регистр отдельных букв («WoW, So MUCH») — решает большинство
            al = [c for c in it["en"] if c.isalpha()]
            upper = sum(c.isupper() for c in al) >= 0.7 * len(al)
        else:
            # английский текст не распознан: регистр берём как у большинства фраз на странице
            votes = [o["en"].upper() == o["en"] for o in page["items"] if any(c.isalpha() for c in o["en"])]
            upper = (sum(votes) * 2 >= len(votes)) if votes else True
        if it["kind"] == "sfx" and geom.get("w_text", 0) > geom["cap"] and geom["w_text"] * 1.1 < geom["w"]:
            # Рамка звука шире самих букв: по краям сердечки, волны, тире. Перевод должен занять
            # столько же, сколько занимали буквы, иначе он выходит заметно шире и крупнее оригинала.
            geom = dict(geom)
            geom["w"] = geom["w_text"] * 1.1
            if geom.get("max_w"):
                geom["max_w"] = min(geom["max_w"], geom["w"] * 1.16)
        if not upper and any(c.isalpha() for c in it["en"]) and typeset.caps_only(font):
            # Оригинал написан строчными («shhh...»), а в шрифте перевода только заглавные.
            # Высоту мы меряли по высоким буквам (h, t), а основная масса строчных ниже —
            # заглавными того же роста перевод выглядел бы заметно крупнее оригинала.
            geom = dict(geom)
            geom["cap"] = geom["cap"] * 0.78
        letters = []
        marked, wcolors = typeset.mark_styles(it["ru"], letters)
        if wcolors:
            st = dict(st, word_colors=wcolors)
        if letters:
            st = dict(st, letter_adj=letters)
        if it.get("fx"):                  # тень, прозрачность, потёртость (наложение — при сборке страницы)
            st = dict(st, fx=dict(it["fx"], seed=int(it["n"]) * 7919 + 13))
        text, missing = typeset.prepare_text(marked, font, upper)
        if missing:
            it["warn"] = (it.get("warn", "") + " В шрифте нет символов: " + " ".join(missing)).strip()
        layer, left, top, info = typeset.render(text, font, geom, st, (x0, y0), free,
                                                bubble=it.get("cls") == "text_bubble", adj=it.get("adj"),
                                                shared=shared, centers=centers,
                                                bold_all=bool(it["bold"] if "bold" in it else it.get("bold_auto")))
        la = np.asarray(layer)[:, :, 3] > 0
        it.pop("rbox", None)
        if la.any():
            ys, xs = np.nonzero(la)
            # где на странице стоит перевод — для выделения и правки мышкой в окне
            it["rbox"] = [int(left + xs.min()), int(top + ys.min()),
                          int(xs.max() - xs.min() + 1), int(ys.max() - ys.min() + 1)]
            g = 6
            taken[max(0, top + int(ys.min()) - g):max(0, top + int(ys.max()) + g),
                  max(0, left + int(xs.min()) - g):max(0, left + int(xs.max()) + g)] = True
        it["info"] = {"size": info["size"], "shrink": info["shrink"], "angle": geom["angle"],
                      "fill": st["fill"], "stroke": st.get("stroke"), "stroke_w": info.get("stroke_w", 0),
                      "align": geom["align"]}
        if not geom.get("vertical") and not (it.get("adj") or {}).get("vert"):
            it["info"]["rows"] = info.get("rows") or []      # как программа разбила перевод на строки
        if st.get("grad"):
            it["info"]["grad"] = st["grad"]
        if info.get("quad"):
            it["info"]["quad"] = info["quad"]          # углы текста в перспективе — для ручек в окне
        short = " ".join("".join(c for c in text if not typeset.is_mark(c)).split())
        short = short if len(short) <= 28 else short[:27] + "…"
        lay = {"n": it["n"], "name": f"{it['n']} {short}", "image": np.asarray(layer), "left": left, "top": top}
        if (it.get("fx") or {}).get("blend", "normal") != "normal":
            lay["blend"] = it["fx"]["blend"]
        return lay, bool(warns)

    @staticmethod
    def _taken_mark(taken: np.ndarray, rbox: list, g: int = 6) -> None:
        x, y, w, h = rbox
        taken[max(0, y - g):max(0, y + h + g), max(0, x - g):max(0, x + w + g)] = True

    def typeset_page(self, i: int, orig: np.ndarray, cleaned: np.ndarray, write: bool = True) -> dict:
        """Вставить перевод на страницу. write=False — только посчитать и держать в памяти (быстрая правка)."""
        page = self.page(i)
        H, W = orig.shape[:2]
        layers, warns = [], []
        self._mark_bold_auto(page, orig, cleaned)
        taken = np.zeros((H, W), bool)  # где на странице уже стоит вставленный перевод
        # Разбор оригинала каждой фразы (буквы, размер, цвет, свободное место) запоминаем: при следующей
        # вставке на этой странице и при первой быстрой правке его не нужно считать заново.
        pre = self._pre_for(page, i)
        others = []
        for it in self._active(page):
            layer, w = self._typeset_item(page, it, orig, cleaned, taken, pre, json.dumps(others))
            layers.append(layer)
            if w:
                warns.append(it["n"])
            if it.get("rbox"):
                others.append(it["rbox"])
        with self._lock:
            self._live = {"i": i, "key": self._live_key(page), "orig": orig, "cleaned": cleaned, "layers": layers,
                          "dirty": True, "jpeg": None, "pre": pre, "bg": self._brushed(page, orig, cleaned)}
            if write:
                self._write_page()
        page["done"] = time.time()
        page["rsig"] = self.render_sig(page)
        page.pop("error", None)
        page["warns"] = warns
        return {"warns": warns}

    def _pre_for(self, page: dict, i: int) -> dict:
        """Запомненный разбор фраз страницы — если чистая страница и рамки фраз те же, что тогда."""
        store = self.__dict__.setdefault("_pre_store", {})
        try:
            st = (self.dir / "clean" / f"{Path(page['file']).stem}.png").stat()
            ck = json.dumps([page["file"], page.get("sig"), st.st_mtime_ns, st.st_size,
                             [[o["n"], o["bbox"], o.get("ebox"), o["kind"], o.get("cls"), o.get("cleaned")] for o in page["items"]]])
        except (OSError, KeyError, TypeError):
            return {}
        got = store.get(page["file"])
        if got and got[0] == ck:
            store[page["file"]] = store.pop(page["file"])        # недавно нужная — в конец очереди
            return got[1]
        pre: dict = {}
        store[page["file"]] = (ck, pre)
        while len(store) > 40:                                   # помним 40 последних страниц
            store.pop(next(iter(store)))
        return pre

    def _mark_bold_auto(self, page: dict, orig: np.ndarray, cleaned: np.ndarray) -> None:
        """Жирные реплики оригинала: у кого штрихи букв заметно толще, чем обычно на этой странице.
        Смотрим только реплики в простых пузырях — там буквы видны чисто."""
        H, W = orig.shape[:2]
        vals = {}
        for it in self._active(page):
            it.pop("bold_auto", None)
            if it["kind"] != "dialog" or it.get("cleaned") != "fast":
                continue
            x, y, w, h = [int(v) for v in it["bbox"]]
            x0, y0, x1, y1 = max(0, x - 3), max(0, y - 3), min(W, x + w + 3), min(H, y + h + 3)
            try:
                r = analyze.stroke_ratio(orig[y0:y1, x0:x1], cleaned[y0:y1, x0:x1])
            except Exception:
                r = None
            if r:
                vals[it["n"]] = r
        if len(vals) < 4:
            return                        # не с чем сравнивать
        med = float(np.median(list(vals.values())))
        for it in self._active(page):
            r = vals.get(it["n"])
            if r and r >= 1.2 * med:
                it["bold_auto"] = True

    # ------------------------------------------------------------------ быстрая правка одной фразы
    def _clean_sig(self, page: dict) -> str:
        fast = bool(self.data["opts"].get("fast", True))
        return hashlib.md5(json.dumps([ALGO, page["sig"], fast] + (["lama"] if self.data["opts"].get("lama") else [])
                                      + [[it["bbox"] for it in self._active(page)
                                                                 if not it.get("copy")]]).encode()).hexdigest()

    def _clean_valid(self, page: dict) -> bool:
        stem = Path(page["file"]).stem
        cfile, sfile = self.dir / "clean" / f"{stem}.png", self.dir / "clean" / f"{stem}.sig"
        try:
            return cfile.is_file() and sfile.is_file() and sfile.read_text() == self._clean_sig(page)
        except OSError:
            return False

    def _live_key(self, page: dict) -> str:
        return json.dumps([page.get("sig"), self._clean_sig(page), self.font("dialog"), self.font("sfx"),
                           [it["n"] for it in self._active(page)]])

    def _smart_fill(self):
        """Заливка для кисти «стереть»: LaMa, если она скачана. Готовые заплатки запоминаются на диске,
        иначе каждая перерисовка страницы снова ждала бы нейросеть."""
        from . import lama
        if not lama.ready(self.root):
            return None
        cdir = self.dir / "lama"

        def fill(bg: np.ndarray, m: np.ndarray, box) -> None:
            y0, y1, x0, x1 = box
            # заплатка зависит от мазка и от того, что под ним и вокруг
            key = hashlib.md5(m[y0:y1, x0:x1].tobytes() + bg[y0:y1, x0:x1].tobytes()
                              + str(box).encode()).hexdigest()[:16]
            f = cdir / f"brush_{key}.png"
            if f.is_file():
                try:
                    patch = load_rgb(f)
                    if patch.shape[:2] == (y1 - y0, x1 - x0):
                        bg[y0:y1, x0:x1] = patch
                        return
                except Exception:
                    pass
            try:
                out = lama.fill(self.root, bg, m.astype(bool))
            except Exception as e:
                print(f"Умная заливка не сработала ({e}) — затираю по соседним точкам", flush=True)
                mm = m[y0:y1, x0:x1]
                bg[y0:y1, x0:x1] = cv2.inpaint(np.ascontiguousarray(bg[y0:y1, x0:x1]), mm, 5, cv2.INPAINT_TELEA)
                return
            bg[y0:y1, x0:x1] = out[y0:y1, x0:x1]
            cdir.mkdir(exist_ok=True)
            Image.fromarray(np.ascontiguousarray(bg[y0:y1, x0:x1])).save(f, compress_level=3)
        return fill

    def _brushed(self, page: dict, orig: np.ndarray, cleaned: np.ndarray):
        """Чистая страница с ручными мазками кисти поверх. None — мазков нет.

        Разбор фраз (цвет, место, размер) всегда идёт по чистой странице без мазков: кисть правит только
        то, что видно под текстом, и поэтому переживает повторную чистку."""
        ops = page.get("brush") or []
        if not ops:
            return None
        bg = cleaned.copy()
        smart = self._smart_fill()
        for op in ops:
            clean.apply_brush(bg, orig, op, smart, cleaned, self._files)
        return bg

    def _bg(self) -> np.ndarray:
        live = self._live
        return live["bg"] if live.get("bg") is not None else live["cleaned"]

    @staticmethod
    def _hidden(page: dict) -> set:
        """Номера фраз, спрятанных глазиком в слоях мастерской."""
        return {it["n"] for it in page.get("items", []) if it.get("hide")}

    # ------------------------------------------------------------------ слои мастерской: порядок, картинки, группы
    def stack(self, page: dict) -> list[dict]:
        """Слои страницы снизу вверх (без чистки и оригинала): фразы {"t": n}, картинки {"i": id, …}, группы {"grp": id, …}.
        Пока картинок и групп не было — просто фразы по порядку."""
        act = [it["n"] for it in self._active(page)]
        st = page.get("layers") or []
        out, seen = [], set()
        for e in st:
            if "t" in e:
                if e["t"] in act and e["t"] not in seen:
                    out.append(e)
                    seen.add(e["t"])
            elif "i" in e or "grp" in e or "p" in e:
                out.append(e)
        tail = [{"t": n} for n in act if n not in seen]       # новые фразы — сверху, по порядку
        return out + tail

    @staticmethod
    def _lkey(e: dict) -> str:
        if "p" in e:
            return f"p:{e['p']}"
        return f"t:{e['t']}" if "t" in e else (f"i:{e['i']}" if "i" in e else f"g:{e['grp']}")

    def _img_render(self, e: dict):
        from . import imglayers
        cache = self.__dict__.setdefault("_imgc", {})
        key = imglayers.sig(e)
        if key not in cache:
            if len(cache) > 40:
                cache.clear()
            cache[key] = imglayers.render(self.dir, e)
        return cache[key]

    def _erased(self, l: dict, ops: list) -> dict:
        """Ластик текста: стёртые места запомнены на странице — буквы под ними не видны,
        как бы фраза ни менялась (текст, шрифт, изгиб)."""
        from . import brushlib
        cache = self.__dict__.setdefault("_ec", {})
        img = l["image"]
        h, w = img.shape[:2]
        key = (l["n"], l["left"], l["top"], img.shape, hashlib.md5(img[..., 3].tobytes()).hexdigest()[:12],
               json.dumps(ops, sort_keys=True))
        if key not in cache:
            H, W = self._live["cleaned"].shape[:2]
            E = np.zeros((h, w), np.float32)
            for op in ops:
                a, (y0, y1, x0, x1) = brushlib.stroke_alpha((H, W), op)
                if a is None:
                    continue
                ly0, ly1 = max(y0, l["top"]), min(y1, l["top"] + h)
                lx0, lx1 = max(x0, l["left"]), min(x1, l["left"] + w)
                if ly1 <= ly0 or lx1 <= lx0:
                    continue
                part = a[ly0 - y0:ly1 - y0, lx0 - x0:lx1 - x0]
                reg = E[ly0 - l["top"]:ly1 - l["top"], lx0 - l["left"]:lx1 - l["left"]]
                if op.get("v") == "restore":
                    reg *= (1.0 - part)
                else:
                    reg += part * (1.0 - reg)
            out = img.copy()
            out[..., 3] = (out[..., 3].astype(np.float32) * (1.0 - E)).astype(np.uint8)
            if len(cache) > 30:
                cache.clear()
            cache[key] = out
        return dict(l, image=cache[key])

    def emask_add(self, i: int, index: int, op: dict | None) -> None:
        """Мазок ластика текста по фразе (None — вернуть всё стёртое)."""
        with self._lock:
            page = self._ws_page(i)
            it = page["items"][index]
            self.mark()
            if op is None:
                it.pop("emask", None)
            else:
                it["emask"] = (it.get("emask") or []) + [op]
            self._touched(page)

    def _layers(self, page: dict, noemask=None) -> list[dict]:
        """Слои для сборки страницы снизу вверх: картинка, место, наложение, видимость.
        Непрозрачность и обтравка (по нижнему слою) уже вложены в картинку слоя."""
        live = self._live
        byn = {l["n"]: l for l in live["layers"]}
        hidden = self._hidden(page)
        st = self.stack(page)
        groups = {e["grp"]: e for e in st if "grp" in e}
        out = []
        for e in st:
            if "grp" in e:
                continue
            g = groups.get(e.get("in"))
            vis = not (g and g.get("hide"))
            if "t" in e:
                l = byn.get(e["t"])
                if l is None:
                    continue
                it_ = next((x for x in page["items"] if x["n"] == e["t"]), None)
                if it_ and it_.get("emask") and e["t"] != noemask:
                    l = self._erased(l, it_["emask"])
                out.append(dict(l, visible=vis and e["t"] not in hidden, clip=False, tid=e["t"]))
            else:
                r = self._paint_render(e) if "p" in e else self._img_render(e)
                if r is None:
                    continue
                img, left, top = r
                op = max(0, min(100, int(e.get("op", 100)))) / 100.0
                if op < 0.999:
                    img = img.copy()
                    img[..., 3] = (img[..., 3].astype(np.float32) * op).astype(np.uint8)
                out.append({"name": e.get("name") or "картинка", "image": img, "left": left, "top": top,
                            "blend": e.get("blend") if e.get("blend") not in (None, "normal") else None,
                            "visible": vis and not e.get("hide"), "clip": bool(e.get("clip")), "id": e.get("i") or e.get("p")})
        base = None
        for l in out:               # обтравка: слой виден только там, где есть нижний «основной» слой
            if not l["clip"]:
                base = l
                continue
            if base is None:
                continue
            img = l["image"].copy()
            h, w = img.shape[:2]
            bh, bw = base["image"].shape[:2]
            a = np.zeros((h, w), np.uint8)
            x0, y0 = max(l["left"], base["left"]), max(l["top"], base["top"])
            x1, y1 = min(l["left"] + w, base["left"] + bw), min(l["top"] + h, base["top"] + bh)
            if x1 > x0 and y1 > y0:
                a[y0 - l["top"]:y1 - l["top"], x0 - l["left"]:x1 - l["left"]] = \
                    base["image"][y0 - base["top"]:y1 - base["top"], x0 - base["left"]:x1 - base["left"], 3]
            img[..., 3] = (img[..., 3].astype(np.uint16) * a // 255).astype(np.uint8)
            l["image"] = img
            l["visible"] = l["visible"] and base["visible"]
        return out

    def _ws_page(self, i: int) -> dict:
        """Страница для правки слоёв: должна быть готова (после «Старт»)."""
        page = self.page(i)
        if not self.live_open(i):
            raise ValueError("Сначала нажми «Старт» — картинки и слои кладутся на готовую страницу с переводом.")
        return page

    def _layers_changed(self, page: dict, st: list, key: str | None = None) -> None:
        page["layers"] = st
        self._touched(page)

    def img_add(self, i: int, data_b64: str, name: str, x=None, y=None, above: str | None = None,
                auto_bg: bool = True) -> dict:
        from . import imglayers
        with self._lock:
            page = self._ws_page(i)
            self.mark()
            iid, (w0, h0) = imglayers.save_upload(self.dir, data_b64)
            W, H = page["w"], page["h"]
            k = min(1.0, 0.45 * W / w0, 0.45 * H / h0)
            w, h = max(4, round(w0 * k)), max(4, round(h0 * k))
            cx = W / 2.0 if x is None else float(x)
            cy = H / 2.0 if y is None else float(y)
            e = {"i": iid, "name": imglayers.clean_name(name), "x": round(cx - w / 2.0, 1), "y": round(cy - h / 2.0, 1),
                 "w": w, "h": h, "sw": w0, "sh": h0}
            bg = ""
            if auto_bg:
                _, bg = imglayers.nobg(self.dir, iid)
                if bg == "ok":
                    e["nobg"] = True
            st = self.stack(page)
            pos = len(st)
            if above:
                k_ = next((n for n, x_ in enumerate(st) if self._lkey(x_) == above), None)
                if k_ is not None:
                    pos = k_ + 1
                    if st[k_].get("in"):
                        e["in"] = st[k_]["in"]
            st.insert(pos, e)
            self._layers_changed(page, st)
            return {"id": iid, "bg": bg}

    def _find(self, st: list, key: str) -> int | None:
        return next((n for n, e in enumerate(st) if self._lkey(e) == key), None)

    def img_set(self, i: int, iid: str, patch: dict) -> None:
        from . import imglayers
        with self._lock:
            page = self._ws_page(i)
            st = self.stack(page)
            k = self._find(st, f"i:{iid}")
            if k is None:
                raise ValueError("Картинки уже нет.")
            self.mark()
            e = dict(st[k])
            num = lambda v, lo, hi: round(max(lo, min(hi, float(v))), 1)
            for f_ in ("x", "y"):
                if f_ in patch:
                    e[f_] = num(patch[f_], -20000, 20000)
            for f_ in ("w", "h"):
                if f_ in patch:
                    e[f_] = num(patch[f_], 2, 20000)
            if "rot" in patch:
                r = (float(patch["rot"]) + 180.0) % 360.0 - 180.0
                e["rot"] = round(r, 1)
                if abs(r) < 0.05:
                    e.pop("rot")
            for f_ in ("flipx", "flipy", "hide", "nobg", "clip"):
                if f_ in patch:
                    if patch[f_]:
                        e[f_] = True
                    else:
                        e.pop(f_, None)
            if "op" in patch:
                e["op"] = int(max(0, min(100, float(patch["op"]))))
                if e["op"] == 100:
                    e.pop("op")
            if "blend" in patch:
                if patch["blend"] in imglayers.BLENDS and patch["blend"] != "normal":
                    e["blend"] = patch["blend"]
                else:
                    e.pop("blend", None)
            if "name" in patch:
                e["name"] = imglayers.clean_name(patch["name"])
            if "adj" in patch:
                a = patch["adj"] or {}
                adj = {k_: int(max(lo, min(hi, float(a.get(k_, 0) or 0))))
                       for k_, lo, hi in (("bright", -100, 100), ("contrast", -100, 100), ("hue", -180, 180), ("sat", -100, 100))}
                adj = {k_: v for k_, v in adj.items() if v}
                if a.get("on") is False:
                    adj["on"] = False
                if adj and any(k_ != "on" for k_ in adj):
                    e["adj"] = adj
                else:
                    e.pop("adj", None)
            if "fx" in patch:
                fx = {}
                f = patch["fx"] or {}
                hx = lambda c, d: c if isinstance(c, str) and re.fullmatch(r"#[0-9a-fA-F]{6}", c) else d
                s2 = f.get("stroke2")
                if isinstance(s2, dict):           # выключенный эффект хранится с настройками
                    fx["stroke2"] = {"on": bool(s2.get("on")), "color": hx(s2.get("color"), "#ffffff"),
                                     "w": int(max(1, min(80, float(s2.get("w", 4))))),
                                     "alpha": int(max(0, min(100, float(s2.get("alpha", 100)))))}
                sh = f.get("shadow")
                if isinstance(sh, dict):
                    fx["shadow"] = {"on": bool(sh.get("on")), "color": hx(sh.get("color"), "#000000"),
                                    "alpha": int(max(0, min(100, float(sh.get("alpha", 60))))),
                                    "dx": int(max(-100, min(100, float(sh.get("dx", 6))))),
                                    "dy": int(max(-100, min(100, float(sh.get("dy", 6))))),
                                    "blur": int(max(0, min(100, float(sh.get("blur", 8)))))}
                gl = f.get("glow")
                if isinstance(gl, dict):
                    fx["glow"] = {"on": bool(gl.get("on")), "color": hx(gl.get("color"), "#ffee66"),
                                  "alpha": int(max(0, min(100, float(gl.get("alpha", 80))))),
                                  "size": int(max(1, min(150, float(gl.get("size", 20)))))}
                od = f.get("order")
                if isinstance(od, list):
                    fx["order"] = [k_ for k_ in od if k_ in ("stroke2", "shadow", "glow")]
                sw_ = f.get("shown")
                if isinstance(sw_, list):
                    sw_ = list(dict.fromkeys(k_ for k_ in sw_ if k_ in ("stroke2", "shadow", "glow")))
                    if sw_:
                        fx["shown"] = sw_
                if any(k_ != "order" for k_ in fx):
                    e["fx"] = fx
                else:
                    e.pop("fx", None)
            st[k] = e
            self._layers_changed(page, st)

    def img_match(self, i: int, iid: str) -> dict:
        """«Подогнать под цвета страницы» — коррекция по месту, где стоит картинка."""
        from . import imglayers
        with self._lock:
            page = self._ws_page(i)
            st = self.stack(page)
            k = self._find(st, f"i:{iid}")
            if k is None:
                raise ValueError("Картинки уже нет.")
            e = st[k]
            src = imglayers.nobg(self.dir, iid)[0] if e.get("nobg") else imglayers.load(self.dir, iid)
            bg = self._bg()
            H, W = bg.shape[:2]
            x0, y0 = max(0, int(e["x"])), max(0, int(e["y"]))
            x1, y1 = min(W, int(e["x"] + e["w"])), min(H, int(e["y"] + e["h"]))
            pad = int(max(e["w"], e["h"]) * 0.25)
            reg = bg[max(0, y0 - pad):min(H, y1 + pad), max(0, x0 - pad):min(W, x1 + pad)]
            adj = imglayers.match_page(src, reg)
            self.img_set(i, iid, {"adj": adj})
            return adj

    def img_mask(self, i: int, iid: str, op: dict) -> None:
        """Маска картинки: добавить, убрать, включить/выключить, мазок (точки — на странице)."""
        with self._lock:
            page = self._ws_page(i)
            st = self.stack(page)
            k = self._find(st, f"i:{iid}")
            if k is None:
                raise ValueError("Картинки уже нет.")
            e = dict(st[k])
            self.mark()
            if op.get("add"):
                e["mask"] = {"on": True, "ops": []}
            elif op.get("del"):
                e.pop("mask", None)
            elif "on" in op and isinstance(e.get("mask"), dict):
                e["mask"] = dict(e["mask"], on=bool(op["on"]))
            elif "fill" in op and isinstance(e.get("mask"), dict):
                e["mask"] = {"on": True, "ops": [{"fill": 1 if op["fill"] else 0}]}
            elif op.get("pts") and isinstance(e.get("mask"), dict):
                sw, sh = float(e.get("sw") or e["w"]), float(e.get("sh") or e["h"])
                w, h = float(e["w"]), float(e["h"])
                cx, cy = float(e["x"]) + w / 2.0, float(e["y"]) + h / 2.0
                a = math.radians(float(e.get("rot", 0) or 0))
                ca, sa = math.cos(a), math.sin(a)
                kx, ky = sw / w, sh / h
                pts = []
                for px, py in op["pts"][:4000]:
                    dx, dy = float(px) - cx, float(py) - cy
                    ux, uy = dx * ca + dy * sa + w / 2.0, -dx * sa + dy * ca + h / 2.0     # поворот назад
                    ux, uy = ux * kx, uy * ky
                    if e.get("flipx"):
                        ux = sw - ux
                    if e.get("flipy"):
                        uy = sh - uy
                    pts.append([round(ux, 1), round(uy, 1)])
                r = max(1.0, float(op.get("r", 10)) * (kx + ky) / 2.0)
                e["mask"] = {"on": True, "ops": (e["mask"].get("ops") or []) + [{"p": pts, "r": round(r, 1), "v": 1 if op.get("v") else 0}]}
            st[k] = e
            self._layers_changed(page, st)

    def layer_del(self, i: int, key: str) -> str:
        with self._lock:
            page = self._ws_page(i)
            st = self.stack(page)
            k = self._find(st, key)
            if k is None:
                raise ValueError("Слоя уже нет.")
            e = st[k]
            if "t" in e:
                raise ValueError("Фразу здесь не удалить: спрячь её глазиком или убери в шаге «Перевод».")
            self.mark()
            if "grp" in e:          # группа: слои остаются, пропадает только папка
                for x in st:
                    if x.get("in") == e["grp"]:
                        x.pop("in", None)
            st.pop(k)
            self._layers_changed(page, st)
            return "grp" if "grp" in e else "img"

    def layer_move(self, i: int, key: str, target: str, where: str) -> None:
        """Перетащить слой (или группу целиком) выше/ниже другого слоя или в группу."""
        with self._lock:
            page = self._ws_page(i)
            st = self.stack(page)
            k = self._find(st, key)
            if k is None or key == target:
                return
            e = st[k]
            if "grp" in e:
                block = [x for x in st if x.get("in") == e["grp"]] + [e]
            else:
                block = [e]
            ids = {id(x) for x in block}
            rest = [x for x in st if id(x) not in ids]
            t = next((n for n, x in enumerate(rest) if self._lkey(x) == target), None)
            if t is None:
                return
            self.mark()
            tgt = rest[t]
            for x in block:
                if x is not e:
                    continue
                if where == "into" and "grp" in tgt and "grp" not in e:
                    e["in"] = tgt["grp"]
                elif "grp" in tgt or "grp" in e:
                    e.pop("in", None)
                elif tgt.get("in"):
                    e["in"] = tgt["in"]
                else:
                    e.pop("in", None)
            if where == "into" and "grp" in tgt:
                pos = t                     # сразу под папкой — верхним в группе
            elif "grp" in tgt and where == "below":
                pos = next((n for n, x in enumerate(rest) if x.get("in") == tgt["grp"]), t)   # под всей группой
            else:
                pos = t + 1 if where == "above" else t
            rest[pos:pos] = block
            self._layers_changed(page, rest)

    def group_new(self, i: int, key: str | None) -> str:
        from . import imglayers
        with self._lock:
            page = self._ws_page(i)
            st = self.stack(page)
            self.mark()
            gid = imglayers.new_id()
            n = sum(1 for x in st if "grp" in x) + 1
            g = {"grp": gid, "name": f"Группа {n}", "open": True}
            k = self._find(st, key) if key else None
            if k is not None and "grp" not in st[k]:
                st[k] = dict(st[k], **{"in": gid})
                st.insert(k + 1, g)
            else:
                st.append(g)
            self._layers_changed(page, st)
            return gid

    def group_set(self, i: int, gid: str, patch: dict) -> None:
        from . import imglayers
        with self._lock:
            page = self._ws_page(i)
            st = self.stack(page)
            k = self._find(st, f"g:{gid}")
            if k is None:
                raise ValueError("Группы уже нет.")
            self.mark()
            g = dict(st[k])
            if "name" in patch:
                g["name"] = imglayers.clean_name(patch["name"])
            for f_ in ("hide", "open"):
                if f_ in patch:
                    g[f_] = bool(patch[f_])
            st[k] = g
            self._layers_changed(page, st)

    def layer_paste(self, i: int, src_i: int, key: str) -> str:
        """Ctrl+C / Ctrl+V: копия картинки или слоя кистей — на эту же или другую страницу."""
        from . import imglayers
        with self._lock:
            src_page = self.page(src_i)
            se = next((e for e in self.stack(src_page) if self._lkey(e) == key), None)
            if se is None or not ("i" in se or "p" in se):
                raise ValueError("Скопированного слоя больше нет.")
            page = self._ws_page(i)
            st = self.stack(page)
            self.mark()
            e = json.loads(json.dumps(se))
            e.pop("in", None)
            nid = imglayers.new_id()
            if "i" in e:
                d = imglayers.folder(self.dir)
                shutil.copyfile(d / f"{se['i']}.png", d / f"{nid}.png")
                e["i"] = nid
                if src_i == i:            # на ту же страницу — чуть сдвигаем, чтобы копию было видно
                    e["x"], e["y"] = float(e.get("x", 0)) + 24, float(e.get("y", 0)) + 24
            else:
                e["p"] = nid
                e["name"] = (e.get("name") or "Кисти") + " копия"
            st.append(e)
            self._layers_changed(page, st)
            return nid

    def img_merge(self, i: int, iid: str) -> str:
        """Слить картинку с картинкой под ней в одну (как «Объединить с предыдущим»)."""
        from . import imglayers
        with self._lock:
            page = self._ws_page(i)
            st = self.stack(page)
            k = self._find(st, f"i:{iid}")
            if k is None:
                k = self._find(st, f"p:{iid}")
            if k is None:
                raise ValueError("Картинки уже нет.")
            low = next((n for n in range(k - 1, -1, -1) if "grp" not in st[n]), None)
            if low is None or not ("i" in st[low] or "p" in st[low]):
                raise ValueError("Слить можно только с картинкой или слоем кистей под ней. Под этим слоем — фраза или ничего.")
            parts = []
            for e in (st[low], st[k]):
                r = self._paint_render(e) if "p" in e else self._img_render(e)
                if r is None:
                    raise ValueError("Картинка не найдена на диске.")
                img, l_, t_ = r
                op = max(0, min(100, int(e.get("op", 100)))) / 100.0
                if op < 0.999:
                    img = img.copy()
                    img[..., 3] = (img[..., 3].astype(np.float32) * op).astype(np.uint8)
                parts.append((img, l_, t_))
            x0 = min(p[1] for p in parts)
            y0 = min(p[2] for p in parts)
            x1 = max(p[1] + p[0].shape[1] for p in parts)
            y1 = max(p[2] + p[0].shape[0] for p in parts)
            canvas = Image.new("RGBA", (x1 - x0, y1 - y0), (0, 0, 0, 0))
            for img, l_, t_ in parts:
                canvas.alpha_composite(Image.fromarray(img, "RGBA"), (l_ - x0, t_ - y0))
            self.mark()
            nid = imglayers.save_array(self.dir, np.asarray(canvas))
            e = {"i": nid, "name": st[low].get("name") or "картинка", "x": x0, "y": y0, "w": x1 - x0, "h": y1 - y0,
                 "sw": x1 - x0, "sh": y1 - y0}
            if st[low].get("in"):
                e["in"] = st[low]["in"]
            st[low] = e
            st.pop(k)
            self._layers_changed(page, st)
            return nid

    # ------------------------------------------------------------------ кисти мастерской: слои кистей, выделение
    def _files(self, kind: str, name: str):
        """Сохранённые маски (выделение, заливка) и заплатки Qwen."""
        from . import brushlib
        if kind == "mask":
            return brushlib.load_mask(self.dir / "masks", name)
        if kind == "patch":
            f = self.dir / "patches" / f"{name}.png"
            if not name or not all(c in "0123456789abcdef" for c in name) or not f.is_file():
                return None
            return np.asarray(Image.open(f).convert("RGB"))
        return None

    def _paint_render(self, e: dict):
        """Слой кистей: все мазки по порядку → (RGBA только там, где есть краска, left, top).
        Новый мазок дорисовывается поверх готового, а не с нуля."""
        from . import brushlib
        live = self._live
        H, W = live["cleaned"].shape[:2]
        cache = self.__dict__.setdefault("_pc", {})
        ops = e.get("ops") or []
        key = e["p"]
        c = cache.get(key)
        sigs = [json.dumps(o, sort_keys=True) for o in ops]
        if not c or c["shape"] != (H, W) or c["sigs"] != sigs[:len(c["sigs"])]:
            c = {"shape": (H, W), "sigs": [], "img": np.zeros((H, W, 4), np.uint8)}
        for o, sg in zip(ops[len(c["sigs"]):], sigs[len(c["sigs"]):]):
            sel = self._files("mask", o["clipf"]) if o.get("clipf") else None
            brushlib.paint(c["img"], o, sel, lambda h: self._files("mask", h))
            c["sigs"].append(sg)
        cache[key] = c
        a = c["img"][..., 3]
        ys, xs = np.nonzero(a)
        if not len(ys):
            return np.zeros((1, 1, 4), np.uint8), 0, 0
        y0, y1, x0, x1 = ys.min(), ys.max() + 1, xs.min(), xs.max() + 1
        return c["img"][y0:y1, x0:x1].copy(), int(x0), int(y0)

    def _sel_get(self, i: int):
        s_ = self.__dict__.get("_sel")
        return s_["m"] if s_ and s_["i"] == i else None

    def _sel_clip(self, i: int) -> str | None:
        """Выделение есть — сохранить его маской, чтобы мазок остался внутри и после перерисовки."""
        from . import brushlib
        m = self._sel_get(i)
        return brushlib.save_mask(self.dir / "masks", m) if m is not None else None

    def _paint_target(self, page: dict, st: list, pid: str | None, create: bool = True):
        """Слой кистей, куда рисовать: выбранный, иначе новый «Кисти N» сразу над чистой страницей."""
        from . import imglayers
        if pid:
            k = self._find(st, f"p:{pid}")
            if k is not None:
                return k
        k = next((n for n, x in enumerate(st) if "p" in x), None)    # слой кистей уже есть — рисуем на нём
        if k is not None:
            return k
        if not create:
            return None
        n = sum(1 for x in st if "p" in x) + 1
        st.insert(0, {"p": imglayers.new_id(), "name": f"Кисти {n}", "ops": []})
        return 0

    def paint_add(self, i: int, pid: str | None, op: dict) -> str:
        with self._lock:
            page = self._ws_page(i)
            st = self.stack(page)
            self.mark()
            k = self._paint_target(page, st, pid)
            clip = self._sel_clip(i)
            if clip and op.get("t") != "fillm":
                op["clipf"] = clip
            e = dict(st[k])
            e["ops"] = (e.get("ops") or []) + [op]
            st[k] = e
            self._layers_changed(page, st)
            return e["p"]

    def layer_new(self, i: int, above: str | None) -> str:
        from . import imglayers
        with self._lock:
            page = self._ws_page(i)
            st = self.stack(page)
            self.mark()
            n = sum(1 for x in st if "p" in x) + 1
            e = {"p": imglayers.new_id(), "name": f"Кисти {n}", "ops": []}
            k = self._find(st, above) if above else None
            if k is None:
                st.insert(0, e)
            else:
                if st[k].get("in") and "grp" not in st[k]:
                    e["in"] = st[k]["in"]
                st.insert(k + 1, e)
            self._layers_changed(page, st)
            return e["p"]

    def layer_set(self, i: int, key: str, patch: dict) -> None:
        """Свойства слоя кистей (имя, видимость, прозрачность, наложение, обтравка)."""
        from . import imglayers
        with self._lock:
            page = self._ws_page(i)
            st = self.stack(page)
            k = self._find(st, key)
            if k is None or "p" not in st[k]:
                raise ValueError("Слоя уже нет.")
            self.mark()
            e = dict(st[k])
            if "name" in patch:
                e["name"] = imglayers.clean_name(patch["name"])
            for f_ in ("hide", "clip"):
                if f_ in patch:
                    if patch[f_]:
                        e[f_] = True
                    else:
                        e.pop(f_, None)
            if "op" in patch:
                e["op"] = int(max(0, min(100, float(patch["op"]))))
                if e["op"] == 100:
                    e.pop("op")
            if "blend" in patch:
                if patch["blend"] in imglayers.BLENDS and patch["blend"] != "normal":
                    e["blend"] = patch["blend"]
                else:
                    e.pop("blend", None)
            if patch.get("clear"):
                e["ops"] = []
            st[k] = e
            self._layers_changed(page, st)

    def _sample(self, i: int, all_layers: bool) -> np.ndarray:
        """Откуда брать цвета для палочки и заливки: вся страница как видна или только чистая страница."""
        return self._compose() if all_layers else self._bg()

    def sel_op(self, i: int, op: dict) -> dict:
        """Выделение: лассо, волшебная палочка, обратить, снять, расширить. Живёт в памяти, пока открыта страница."""
        from . import brushlib
        with self._lock:
            page = self._ws_page(i)
            H, W = self._live["cleaned"].shape[:2]
            cur = self._sel_get(i)
            kind = op.get("kind")
            new = None
            if kind == "lasso":
                new = brushlib.lasso((H, W), op.get("polys") or [])
            elif kind == "wand":
                new = brushlib.region(self._sample(i, bool(op.get("all", True))), float(op["x"]), float(op["y"]),
                                      int(op.get("tol", 32)), bool(op.get("contig", True)), bool(op.get("aa", True)))
            elif kind == "box":
                x0, y0, x1, y1 = (int(round(float(v))) for v in op["box"])
                new = np.zeros((H, W), np.uint8)
                new[max(0, min(y0, y1)):max(y0, y1), max(0, min(x0, x1)):max(x0, x1)] = 255
            elif kind == "all":
                cur = np.full((H, W), 255, np.uint8)
            elif kind == "invert":
                cur = (255 - cur) if cur is not None else np.full((H, W), 255, np.uint8)
            elif kind == "feather" and cur is not None:     # растушевка: мягкий край выделения
                r_ = max(0.5, float(op.get("px", 4)))
                k_ = int(r_ * 3) * 2 + 1
                cur = cv2.GaussianBlur(cur, (k_, k_), r_ / 2.0)
            elif kind == "clear":
                cur = None
            elif kind == "grow" and cur is not None:
                cur = brushlib.grow(cur, int(op.get("px", 2)))
            if new is not None:
                g = int(op.get("grow", 0) or 0)
                if g:
                    new = brushlib.grow(new, g)
                mode = op.get("mode", "new")
                if mode == "add" and cur is not None:
                    cur = np.maximum(cur, new)
                elif mode == "sub" and cur is not None:
                    cur = np.minimum(cur, 255 - new)
                elif mode == "and" and cur is not None:
                    cur = np.minimum(cur, new)
                else:
                    cur = new
            if cur is not None and not (cur > 127).any():
                cur = None
            self.__dict__["_sel"] = {"i": i, "m": cur} if cur is not None else None
            return self.sel_info(i)

    def sel_info(self, i: int) -> dict:
        from . import brushlib
        m = self._sel_get(i)
        if m is None:
            return {"sel": None}
        ys, xs = np.nonzero(m > 127)
        return {"sel": {"outline": brushlib.outline(m), "box": [int(xs.min()), int(ys.min()), int(xs.max() - xs.min() + 1), int(ys.max() - ys.min() + 1)]}}

    def bucket(self, i: int, pid: str | None, op: dict) -> str:
        """Заливка цветом по похожему цвету от точки (на слой кистей)."""
        from . import brushlib
        with self._lock:
            self._ws_page(i)
            m = brushlib.region(self._sample(i, bool(op.get("all", True))), float(op["x"]), float(op["y"]),
                                int(op.get("tol", 24)), bool(op.get("contig", True)), bool(op.get("aa", True)))
            sel = self._sel_get(i)
            if sel is not None:
                m = np.minimum(m, sel)
            h = brushlib.save_mask(self.dir / "masks", m)
        return self.paint_add(i, pid, {"t": "fillm", "maskf": h, "c": op.get("c", "#000000"), "op": op.get("op", 100)})

    def fill_sel(self, i: int, pid: str | None, how: str, color: str = "#000000") -> str:
        """«Залить» выделение цветом (на слой кистей) или «Заполнить» умной заливкой (по чистой странице)."""
        from . import brushlib
        with self._lock:
            page = self._ws_page(i)
            m = self._sel_get(i)
            if m is None:
                if how == "lama":
                    raise ValueError("Сначала выдели место — лассо или волшебной палочкой.")
                m = np.full(self._live["cleaned"].shape[:2], 255, np.uint8)      # без выделения — весь слой (как в фотошопе)
            h = brushlib.save_mask(self.dir / "masks", m)
            if how == "color":
                return self.paint_add(i, pid, {"t": "fillm", "maskf": h, "c": color, "op": 100})
            if how == "erase":
                return self.paint_add(i, pid, {"t": "fillm", "maskf": h, "erase": True, "op": 100})
            self.mark()
            if not self.brush_add(i, {"t": "erase", "maskf": h}):
                raise ValueError("Сначала нажми «Старт».")
            return ""

    def fill_path(self, i: int, pid: str | None, polys: list, color: str, opac: int, erase: bool = False) -> str:
        """«Залить контур» пера: замкнутые (или замыкаемые) кривые → маска → краска на слой кистей."""
        from . import brushlib
        with self._lock:
            self._ws_page(i)
            H, W = self._live["cleaned"].shape[:2]
            m = np.zeros((H, W), np.uint8)
            pp = [np.round(np.asarray(p_, np.float64) * 16).astype(np.int32).reshape(-1, 1, 2) for p_ in polys if len(p_) >= 3]
            if not pp:
                raise ValueError("Контур слишком маленький — поставь хотя бы три точки.")
            cv2.fillPoly(m, pp, 255, cv2.LINE_AA, 4)      # координаты с точностью 1/16 пикселя, край сглажен
            if not m.any():
                raise ValueError("Контур за пределами страницы.")
            h = brushlib.save_mask(self.dir / "masks", m)
            o = {"t": "fillm", "maskf": h, "op": int(max(1, min(100, opac)))}
            if erase:
                o["erase"] = True
            else:
                o["c"] = color
            return self.paint_add(i, pid, o)

    def qwen_crop(self, i: int) -> tuple[np.ndarray, tuple, str]:
        """Кусок чистой страницы вокруг выделения — для Qwen. → (картинка, (x0, y0), имя маски)."""
        from . import brushlib
        with self._lock:
            self._ws_page(i)
            m = self._sel_get(i)
            if m is None:
                raise ValueError("Сначала выдели место — лассо или волшебной палочкой.")
            ys, xs = np.nonzero(m > 127)
            H, W = m.shape
            bw, bh = xs.max() - xs.min() + 1, ys.max() - ys.min() + 1
            pad = int(max(48, 0.35 * max(bw, bh)))
            x0, y0 = max(0, xs.min() - pad), max(0, ys.min() - pad)
            x1, y1 = min(W, xs.max() + pad + 1), min(H, ys.max() + pad + 1)
            h = brushlib.save_mask(self.dir / "masks", m)
            return np.ascontiguousarray(self._bg()[y0:y1, x0:x1]), (int(x0), int(y0)), h

    def qwen_sfx_crop(self, i: int, index: int) -> tuple[np.ndarray, tuple, dict]:
        """Кусок оригинала вокруг звука — Qwen перерисует надпись в нём. → (картинка, (x0, y0), фраза)."""
        with self._lock:
            page = self._ws_page(i)
            it = page["items"][index]
            x, y, w, h = (int(v) for v in it["bbox"])
            orig = self._live["orig"]
            H, W = orig.shape[:2]
            pad = int(max(40, 0.45 * max(w, h)))
            x0, y0, x1, y1 = max(0, x - pad), max(0, y - pad), min(W, x + w + pad), min(H, y + h + pad)
            return np.ascontiguousarray(orig[y0:y1, x0:x1]), (x0, y0), dict(it)

    def qwen_sfx_layer(self, i: int, index: int, res: np.ndarray, box: tuple, text: str) -> str:
        """Готовый рисунок Qwen — новым слоем-картинкой над чистой страницей (только место звука, мягкий край).
        Фраза-текст прячется глазиком: надпись теперь нарисована."""
        from . import imglayers
        with self._lock:
            page = self._ws_page(i)
            it = page["items"][index]
            x, y, w, h = (int(v) for v in it["bbox"])
            x0, y0 = box
            ch, cw = res.shape[:2]
            m = np.zeros((ch, cw), np.uint8)
            g = int(max(10, 0.25 * max(w, h)))          # с запасом: русские буквы бывают шире английских
            cv2.rectangle(m, (max(0, x - x0 - g), max(0, y - y0 - g)), (min(cw, x - x0 + w + g), min(ch, y - y0 + h + g)), 255, -1)
            k = int(max(3, g // 2)) * 2 + 1
            m = cv2.GaussianBlur(m, (k, k), g / 3.0)
            # где Qwen ничего не поменял, слой прозрачный — сквозь него видна чистая страница и другие слои
            orig = self._live["orig"][y0:y0 + ch, x0:x0 + cw].astype(np.int16)
            diff = np.abs(res.astype(np.int16) - orig).max(axis=2)
            ch_ = cv2.dilate((diff > 18).astype(np.uint8) * 255, np.ones((5, 5), np.uint8))
            ch_ = cv2.GaussianBlur(ch_, (7, 7), 2)
            a = (m.astype(np.float32) / 255.0) * np.maximum(ch_.astype(np.float32) / 255.0, 0.0)
            rgba = np.dstack([res, (a * 255).astype(np.uint8)])
            self.mark()
            iid = imglayers.save_array(self.dir, rgba)
            e = {"i": iid, "name": f"Qwen: {text}"[:60], "x": x0, "y": y0, "w": cw, "h": ch, "sw": cw, "sh": ch}
            st = self.stack(page)
            k_ = self._find(st, f"t:{it['n']}")
            st.insert(k_ + 1 if k_ is not None else len(st), e)
            it["hide"] = True
            self._layers_changed(page, st)
            return iid

    def qwen_patch(self, i: int, patch: np.ndarray, box: tuple, maskh: str) -> None:
        pf = hashlib.md5(patch.tobytes()).hexdigest()[:16]
        d = self.dir / "patches"
        d.mkdir(parents=True, exist_ok=True)
        Image.fromarray(patch).save(d / f"{pf}.png", compress_level=3)
        with self._lock:
            self.mark()
            if not self.brush_add(i, {"t": "patch", "maskf": maskh, "pf": pf, "box": list(box)}):
                raise ValueError("Страница не готова — нажми «Старт».")

    def _compose(self, skip: str | None = None, noemask=None) -> np.ndarray:
        live = self._live
        H, W = live["cleaned"].shape[:2]
        canvas = Image.fromarray(self._bg()).convert("RGBA")
        for l in self._layers(self.page(live["i"]), noemask=noemask):
            if not l["visible"] or (skip and (l.get("id") == skip or ("tid" in l and f"t:{l['tid']}" == skip))):
                continue           # слой спрятан в мастерской (глазик) или нужен вид «без этого слоя»
            layer = Image.fromarray(l["image"], "RGBA")
            left, top = l["left"], l["top"]
            if left < W and top < H and left + layer.width > 0 and top + layer.height > 0:
                if l.get("blend"):
                    canvas = _blend_onto(canvas, l["image"], left, top, l["blend"])
                    continue
                canvas.alpha_composite(layer, (max(0, left), max(0, top)),
                                       (max(0, -left), max(0, -top), layer.width, layer.height))
        wm = watermark.layer(W, H)
        if wm is not None:
            canvas.alpha_composite(Image.fromarray(wm["image"], "RGBA"), (wm["left"], wm["top"]))
        return np.asarray(canvas.convert("RGB"))

    def _write_page(self) -> None:
        """Записать на диск PNG и PSD страницы, которая сейчас в памяти."""
        live = self._live
        page = self.page(live["i"])
        stem = self.out_name(page)
        H, W = live["cleaned"].shape[:2]
        final = self._compose()
        self.out.mkdir(parents=True, exist_ok=True)
        save_img(final, self.out / f"{stem}.png", compress_level=4)
        stack = []
        if self.data["opts"].get("psd_original"):
            stack.append({"name": "Оригинал", "image": live["orig"], "left": 0, "top": 0, "visible": False})
        stack.append({"name": "Чистая страница", "image": self._bg(), "left": 0, "top": 0})
        wm = watermark.layer(W, H)          # знак — отдельным верхним слоем, его можно скрыть в фотошопе
        mine = [{"name": l["name"], "image": l["image"], "left": l["left"], "top": l["top"], "visible": l["visible"]}
                for l in self._layers(page) if l["visible"] or "id" in l]     # спрятанная фраза в PSD не идёт, картинка — выключенной
        if self.data["opts"].get("psd", True):
            psd.write_psd(str(self.out / f"{stem}.psd"), W, H, stack + mine + ([wm] if wm else []), final)
        else:                                # PSD выключен в настройках: старый PSD уже не совпадает с PNG — убираем
            old = self.out / f"{stem}.psd"
            if old.is_file():
                try:
                    old.unlink()
                except OSError:
                    pass
        live["dirty"] = False
        live["jpeg"] = None

    def unsaved(self) -> bool:
        """Есть ли правки, которые пока только в памяти (PNG и PSD ещё не перезаписаны)."""
        live = self._live
        return bool(live and live.get("dirty"))

    def copy_plain(self) -> int:
        """Страницы, которые программа не трогает (на них нет текста или нет перевода), тоже кладём в «Готово»,
        чтобы там лежала вся глава целиком. Оригиналы не перемещаются — делается копия в PNG."""
        n = 0
        wsig = watermark.sig()
        redo = self.data.get("plain_wm") != wsig          # знак включили, выключили или поменяли
        for page in self.data.get("pages", []):
            if self._active(page):
                continue
            src = self.src / page["file"]
            dst = self.out / f"{self.out_name(page)}.png"
            try:
                if not src.is_file() or (not redo and dst.is_file() and dst.stat().st_mtime >= src.stat().st_mtime):
                    continue
                self.out.mkdir(parents=True, exist_ok=True)
                if wsig:
                    save_img(watermark.apply(load_rgb(src)), dst, compress_level=4)
                elif src.suffix.lower() == ".png":
                    shutil.copyfile(src, dst)
                else:
                    save_img(load_rgb(src), dst, compress_level=4)
                stale_psd = dst.with_suffix(".psd")       # страница раньше была с переводом, теперь без него
                if stale_psd.is_file():
                    stale_psd.unlink()
                n += 1
            except OSError:
                import traceback
                traceback.print_exc()
        if self.data.get("plain_wm") != wsig:
            self.data["plain_wm"] = wsig
            self.save()
        return n

    def flush(self) -> None:
        """Дописать на диск то, что после быстрых правок есть только в памяти."""
        with self._lock:
            t, self._timer = self._timer, None
            if t:
                t.cancel()
            if self._live and self._live.get("dirty"):
                try:
                    self._write_page()
                except Exception:
                    import traceback
                    traceback.print_exc()

    def _flush_later(self, delay: float = 2.5) -> None:
        import threading
        with self._lock:
            if self._timer:
                self._timer.cancel()
            self._timer = threading.Timer(delay, self.flush)
            self._timer.daemon = True
            self._timer.start()

    def live_open(self, i: int) -> bool:
        """Подготовить страницу к быстрой правке: чистая страница и слои всех фраз — в памяти."""
        with self._lock:
            page = self.page(i)
            if not page.get("done") or page.get("error") or not self._active(page) or not self._clean_valid(page):
                return False
            if self._live and self._live["i"] == i and self._live.get("key") == self._live_key(page):
                return True
            self.flush()
            stale = self.needs_render(page)
            stem = Path(page["file"]).stem
            orig = load_rgb(self.src / page["file"])
            cleaned = load_rgb(self.dir / "clean" / f"{stem}.png")
            done = page.get("done")
            self.typeset_page(i, orig, cleaned, write=False)
            if stale:
                self.save()
                self._flush_later()
            else:
                # на диске уже лежит то же самое: файлы и отметку времени не трогаем
                self._live["dirty"] = False
                page["done"] = done
            return True

    def live_update(self, i: int, index: int) -> bool:
        """Перерисовать одну фразу после правки. False — быстро нельзя (нужна чистка), нужен обычный запуск."""
        with self._lock:
            page = self.page(i)
            it = page["items"][index]
            if not self.live_open(i):
                return False
            live = self._live
            pos = next((k for k, l in enumerate(live["layers"]) if l["n"] == it["n"]), None)
            if pos is None:
                return False
            taken = np.zeros(live["cleaned"].shape[:2], bool)
            others = []
            for o in self._active(page):     # как при обычном проходе: место заняли только фразы, идущие раньше
                if o is it:
                    break
                if o.get("rbox"):
                    self._taken_mark(taken, o["rbox"])
                    others.append(o["rbox"])
            layer, w = self._typeset_item(page, it, live["orig"], live["cleaned"], taken, live["pre"], json.dumps(others))
            live["layers"][pos] = layer
            live["dirty"], live["jpeg"] = True, None
            warns = [n for n in page.get("warns", []) if n != it["n"]] + ([it["n"]] if w else [])
            page["warns"] = warns
            page["done"] = time.time()
            page["rsig"] = self.render_sig(page)
            self.save()
            self._flush_later()
            return True

    # ------------------------------------------------------------------ кисть
    def brush_add(self, i: int, op: dict) -> bool:
        """Мазок кистью по готовой странице. False — страница ещё не готова (сначала «Старт»)."""
        with self._lock:
            page = self.page(i)
            if not self.live_open(i):
                return False
            live = self._live
            page.setdefault("brush", []).append(op)
            if live.get("bg") is None:
                live["bg"] = live["cleaned"].copy()
            clean.apply_brush(live["bg"], live["orig"], op, self._smart_fill(), live["cleaned"], self._files)
            self._touched(page)
            return True

    def brush_object(self, i: int, tool: str, box: list[float]) -> str:
        """«По объекту»: в рамке нейросеть SAM находит точный контур — и кисть срабатывает по нему.
        Возвращает "" или текст ошибки."""
        from . import sam
        with self._lock:
            if not self.live_open(i):
                return "Сначала нажми «Старт», чтобы страница была перерисована."
            live = self._live
            # для «стереть» ищем остаток на готовой странице, для «вернуть оригинал» — объект на оригинале
            img = live["orig"] if tool == "orig" else (live["bg"] if live.get("bg") is not None else live["cleaned"])
            img = np.ascontiguousarray(img)
        m = sam.segment(self.root, img, box)
        if m is None:
            return "В рамке не нашлось объекта — обведи его плотнее."
        polys = sam.outline(m)
        if not polys:
            return "В рамке не нашлось объекта — обведи его плотнее."
        op = {"t": "orig" if tool == "orig" else "erase", "poly": [[[round(x, 1), round(y, 1)] for x, y in p] for p in polys],
              "grow": 2 if tool == "orig" else 3}
        return "" if self.brush_add(i, op) else "Сначала нажми «Старт», чтобы страница была перерисована."

    def brush_clear(self, i: int) -> bool:
        with self._lock:
            page = self.page(i)
            if not page.get("brush"):
                return False
            page.pop("brush", None)
            if self.live_open(i):
                self._live["bg"] = None
                self._touched(page)
            else:
                self.save()
            return True

    def _touched(self, page: dict) -> None:
        live = self._live
        live["dirty"], live["jpeg"] = True, None
        page["done"] = time.time()
        page["rsig"] = self.render_sig(page)
        self.save()
        self._flush_later()

    # ------------------------------------------------------------------ отмена и повтор
    def mark(self, key: str | None = None) -> None:
        """Запомнить состояние перед правкой. Одинаковые правки подряд (набор текста, протяжка мышью)
        складываются в один шаг отмены."""
        now = time.time()
        if key and self._ulast and self._ulast[0] == key and now - self._ulast[1] < 2.5:
            self._ulast = (key, now)
            return
        self._ulast = (key, now)
        self._undo.append(json.dumps(self.data, ensure_ascii=False))
        labs = self.__dict__.setdefault("_ulab", [])
        labs.append((getattr(self, "hint", "") or "Правка", now))
        del self._undo[:-60]
        del labs[:-60]
        self._redo.clear()
        self.__dict__.setdefault("_rlab", []).clear()

    def forget_history(self) -> None:
        self._undo.clear()
        self._redo.clear()
        self.__dict__.setdefault("_ulab", []).clear()
        self.__dict__.setdefault("_rlab", []).clear()
        self._ulast = None

    def history(self) -> dict:
        return {"undo": len(self._undo), "redo": len(self._redo)}

    def history_list(self, n: int = 10) -> dict:
        """Последние действия (новые сверху) — для списка по правой кнопке на «Отменить»."""
        ul, rl = self.__dict__.get("_ulab", []), self.__dict__.get("_rlab", [])
        ul = ul[-len(self._undo):] if self._undo else []
        rl = rl[-len(self._redo):] if self._redo else []
        now = time.time()
        undo = [{"label": l, "ago": int(now - t)} for l, t in reversed(ul[-n:])]
        redo = [{"label": l, "ago": int(now - t)} for l, t in reversed(rl[-n:])]
        return {"undo": undo, "redo": redo}

    def step(self, back: bool = True) -> dict:
        """Отменить последнюю правку (back) или вернуть отменённую. Возвращает номер изменившейся страницы."""
        with self._lock:
            src, dst = (self._undo, self._redo) if back else (self._redo, self._undo)
            ul, rl = self.__dict__.setdefault("_ulab", []), self.__dict__.setdefault("_rlab", [])
            sl, dl = (ul, rl) if back else (rl, ul)
            cur = json.dumps(self.data, ensure_ascii=False)
            snap = None
            lab = ("Правка", time.time())
            while src:
                snap = src.pop()
                if sl:
                    lab = sl.pop()
                if snap != cur and self._differs(json.loads(snap), self.data):
                    break
                snap = None
            if snap is None:
                return {"ok": False}
            dst.append(cur)
            dl.append(lab)
            self._ulast = None
            old, self.data = self.data, json.loads(snap)
            changed = self._after_restore(old)
            self.save()
            return {"ok": True, "page": changed[0] if changed else None}

    @staticmethod
    def _differs(a: dict, b: dict) -> bool:
        """Отличается ли что-то, кроме служебных отметок (время, подписи, результат раскладки)."""
        skip = {"done", "rsig", "warns", "info", "rbox", "warn", "bold_auto", "error"}

        def strip(x):
            if isinstance(x, dict):
                return {k: strip(v) for k, v in x.items() if k not in skip}
            if isinstance(x, list):
                return [strip(v) for v in x]
            return x
        return strip(a) != strip(b)

    def _after_restore(self, old: dict) -> list[int]:
        """После отмены данные уже прежние — привести к ним готовые страницы."""
        po, pn = old.get("pages", []), self.data.get("pages", [])
        fonts_same = old.get("fonts") == self.data.get("fonts")
        if len(po) != len(pn):
            self._drop_live()
            return []
        changed = [i for i in range(len(pn)) if self._differs(po[i], pn[i]) or (not fonts_same and self._active(pn[i]))]
        for i in changed:
            page = pn[i]
            try:
                self.refresh_numbered(i) if [(x["n"], x["kind"], x["bbox"]) for x in po[i]["items"]] != \
                    [(x["n"], x["kind"], x["bbox"]) for x in page["items"]] else None
            except Exception:
                pass
            if not page.get("done") or not self._clean_valid(page):
                if self._live and self._live["i"] == i:
                    self._drop_live()
                continue
            live = self._live
            a, b = po[i]["items"], page["items"]
            idx = [k for k in range(len(b))] if len(a) != len(b) else [k for k in range(len(b)) if self._differs(a[k], b[k])]
            quick = (fonts_same and live and live["i"] == i and len(a) == len(b) and len(idx) <= 4
                     and live.get("key") == self._live_key(page))
            if quick:
                if (po[i].get("brush") or []) != (page.get("brush") or []):
                    live["bg"] = self._brushed(page, live["orig"], live["cleaned"])
                ok = True
                for k in idx:
                    act = self._active(page)
                    if not any(x is b[k] for x in act):
                        ok = False
                        break
                    ok = self.live_update(i, k) and ok
                if ok:
                    self._touched(page)
                    continue
            # страница изменилась сильнее — собираем её заново из прежних данных
            if live and live["i"] != i:
                self.flush()
            self._drop_live()
            page["rsig"] = ""
            try:
                self.live_open(i)
            except Exception:
                import traceback
                traceback.print_exc()
        return changed

    def _drop_live(self) -> None:
        t, self._timer = self._timer, None
        if t:
            t.cancel()
        self._live = None

    def under_jpeg(self, i: int, key: str) -> bytes | None:
        """Что откроется под ластиком — для живого показа, пока ведёшь мазок.
        p:<id> — страница без этого слоя кистей (кисть и карандаш в режиме «Стирать»);
        t:<n> — без фразы (ластик текста); r:<n> — фраза без стёртых мест (ластик текста с Alt — вернуть)."""
        import io
        kind, _, ref = key.partition(":")
        with self._lock:
            if not self.live_open(i):
                return None
            st = self.stack(self.page(i))
            if kind == "p":
                if not any(e.get("p") == ref for e in st):
                    return None
                img = self._compose(skip=ref)
            elif kind in ("t", "r"):
                n = next((e["t"] for e in st if "t" in e and str(e["t"]) == ref), None)
                if n is None:
                    return None
                img = self._compose(skip=f"t:{n}") if kind == "t" else self._compose(noemask=n)
            else:
                return None
            buf = io.BytesIO()
            Image.fromarray(img).save(buf, "JPEG", quality=93, subsampling=0)
            return buf.getvalue()

    def live_jpeg(self, i: int) -> bytes | None:
        """Картинка страницы из памяти, пока она новее файла на диске."""
        with self._lock:
            live = self._live
            if not live or live["i"] != i or not live.get("dirty"):
                return None
            if live.get("jpeg") is None:
                import io
                buf = io.BytesIO()
                Image.fromarray(self._compose()).save(buf, "JPEG", quality=93, subsampling=0)
                live["jpeg"] = buf.getvalue()
            return live["jpeg"]

    def run(self, pages: list[int], progress, cancelled, ctx: dict) -> dict:
        errors = []
        self.forget_history()   # после перерисовки отменять прежние правки уже нельзя: страницы на диске другие
        self.flush()     # быстрые правки, которые ещё только в памяти, — сначала на диск
        for i in pages:  # старые ошибки больше не актуальны
            self.page(i).pop("error", None)
        self.save()
        ctx["cancelled"] = cancelled
        if len(pages) > 1 and ctx.get("cleaner") != "lama":
            def btick(sec, part=""):
                what = part if part.startswith("запуск") else f"Qwen стирает текст ({part})"
                st = comfy.step_text() if not part.startswith("запуск") else ""
                progress(0, len(pages), f"{what}… {st + ' · ' if st else ''}{int(sec // 60)} мин {int(sec % 60)} с")
            ctx["tick"] = btick

            def need_server():
                server = ctx.get("server") or comfy.find_server(ctx.get("comfy_url", ""))
                if not server:
                    server = comfy.start_server(paths.data(self.root), ctx.get("comfy_dir", ""),
                                                tick=lambda sec: btick(sec, "запускаю ComfyUI"), cancelled=cancelled)
                ctx["server"] = server
                return server
            try:
                self.qwen_batch(pages, progress, cancelled, ctx, need_server)
            except comfy.ComfyError as e:
                if str(e) == "Остановлено":
                    raise Cancelled()
                raise
        for k, i in enumerate(pages):
            if cancelled():
                raise Cancelled()
            page = self.page(i)
            progress(k, len(pages), f"Стр. {i + 1}: чистка ({page['file']})")
            def tick(sec, part="", k=k, i=i):
                if "LaMa" in part:
                    progress(k, len(pages), f"Стр. {i + 1}: умная заливка LaMa стирает текст…")
                    return
                what = part if part.startswith("запуск") else f"Qwen стирает текст ({part})"
                st = comfy.step_text() if not part.startswith("запуск") else ""
                progress(k, len(pages), f"Стр. {i + 1}: {what}… {st + ' · ' if st else ''}{int(sec // 60)} мин {int(sec % 60)} с")

            try:
                c = ctx                 # общий: адрес запущенного ComfyUI нужен и следующим страницам
                c["tick"] = tick
                c["cancelled"] = cancelled
                orig, cleaned = self.clean_page(i, c)
                progress(k, len(pages), f"Стр. {i + 1}: вставляю перевод")
                self.typeset_page(i, orig, cleaned)
            except comfy.ComfyError as e:
                if str(e) == "Остановлено":
                    raise Cancelled()
                page["error"] = str(e)
                errors.append(f"Стр. {i + 1}: {e}")
                if "не принял" in str(e):
                    self.save()
                    raise
            except Cancelled:
                raise
            except Exception as e:  # одна плохая страница не должна ронять всю главу
                page["error"] = f"{type(e).__name__}: {e}"
                errors.append(f"Стр. {i + 1}: {type(e).__name__}: {e}")
            self.save()
        progress(len(pages), len(pages), "Копирую страницы без текста в папку с готовыми")
        try:
            self.copy_plain()
        except Exception:
            pass
        progress(len(pages), len(pages), "Готово" if not errors else "Готово, но есть ошибки")
        return {"errors": errors}


def parse_answer(text: str, expected: list[int]) -> dict[int, str]:
    """Разобрать ответ ChatGPT в {номер: перевод}.

    Понимает и обычный список «12. текст», и список, у которого при копировании из ChatGPT
    пропали номера (строки стали начинаться с «*» или «•»): такие строки идут по порядку
    за последним номером. Пустой пункт означает «не трогать»; ChatGPT превращает «5. -»
    во вложенный пустой пункт, поэтому два пустых пункта подряд считаются одним.
    """
    expected = sorted(expected)

    def nxt(n):
        for e in expected:
            if n is None or e > n:
                return e
        return (n or 0) + 1

    got: dict[int, str] = {}
    cur = None            # номер последнего пункта
    empty_open = False    # последний пункт пустой и ещё не «съел» вложенный пустой пункт
    for raw in text.replace("\r", "").split("\n"):
        line = raw.strip()
        if not line or line.startswith("===") or line.startswith("```"):
            continue
        m = re.match(r"^\**(\d{1,5})\**\s*[\.\)\:]\s*(.*)$", line)
        b = re.match(r"^[\*•·▪◦\u2022\u25cf\-–—]\s*(.*)$", line) if not m else None
        if m:
            cur = int(m.group(1))
            body = m.group(2).strip().strip("*").strip()
        elif b is not None and cur is not None:
            body = b.group(1).strip().strip("*").strip()
            if body in ("-", "—", "–"):
                body = ""
            if not body and empty_open:
                empty_open = False      # вложенный пустой пункт того же номера
                continue
            cur = nxt(cur)
        elif cur is not None:
            got[cur] = (got.get(cur, "") + " " + line.strip("*").strip()).strip()
            empty_open = False
            continue
        else:
            continue
        got[cur] = body
        empty_open = not body
    return got


PROMPT_HEAD = """
Ты переводишь комикс с английского на русский. Я приложил страницы комикса: на каждой фразе стоит красная рамка с номером. Ниже — распознанный текст с теми же номерами.

Как переводить:
1. Смотри на картинки: кто говорит, кому, какого пола персонажи, какая эмоция и что происходит в сцене. От этого зависят род глаголов, «ты» или «вы» и тон.
2. Пиши живым разговорным русским, как в хорошем переводе комиксов, а не дословно.
3. Перевод должен быть примерно той же длины, что и оригинал: он должен поместиться на то же место.
4. Строки с пометкой [ЗВУК] — звуковые эффекты. Дай короткий русский звук (например BOOM → БУМ).
5. Имена и прозвища пиши одинаково во всех фразах.
6. Текст распознан автоматически и может содержать ошибки — если видишь ошибку, верь картинке.
7. Если под номером не реплика и не звук, а надпись, которая является частью рисунка (на одежде, этикетке, вывеске), или мусор распознавания — напиши после номера слово ПРОПУСК.

Формат ответа — строго список «номер. перевод», по одной строке на каждый номер, без пропусков, без объединения фраз, без пояснений и без оригинала.
ВАЖНО: весь ответ помести в один блок кода (между строками ```), чтобы номера не превратились в маркеры списка и не сбились при копировании.
"""


def _blend_onto(canvas: Image.Image, img: np.ndarray, left: int, top: int, mode: str) -> Image.Image:
    """Положить слой текста с режимом наложения (как в фотошопе): сквозь буквы видна фактура рисунка."""
    W, H = canvas.size
    h, w = img.shape[:2]
    x0, y0, x1, y1 = max(0, left), max(0, top), min(W, left + w), min(H, top + h)
    if x1 <= x0 or y1 <= y0:
        return canvas
    base = np.asarray(canvas).astype(np.float32)
    b = base[y0:y1, x0:x1, :3] / 255.0
    f = img[y0 - top:y1 - top, x0 - left:x1 - left].astype(np.float32)
    a = f[..., 3:4] / 255.0
    f = f[..., :3] / 255.0
    if mode == "multiply":
        r = b * f
    elif mode == "screen":
        r = 1 - (1 - b) * (1 - f)
    elif mode == "overlay":
        r = np.where(b < 0.5, 2 * b * f, 1 - 2 * (1 - b) * (1 - f))
    elif mode == "softlight":       # формула фотошопа
        d = np.where(b <= 0.25, ((16 * b - 12) * b + 4) * b, np.sqrt(b))
        r = np.where(f <= 0.5, b - (1 - 2 * f) * b * (1 - b), b + (2 * f - 1) * (d - b))
    else:
        r = f
    out = base.copy()
    out[y0:y1, x0:x1, :3] = (b * (1 - a) + r * a) * 255.0
    return Image.fromarray(np.clip(out, 0, 255).astype(np.uint8), "RGBA")
