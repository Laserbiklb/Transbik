"""Где что лежит. Всё — в папке программы:
   app\\ — сама программа, python\\ — свой Python, libs\\ — окно и дополнения, models\\ — модели,
   data\\ — всё своё: настройки, «Проекты», недавние главы, журналы, отчёты. При обновлении data\\ не трогается."""
from __future__ import annotations

from pathlib import Path


def data(root) -> Path:
    return Path(root) / "data"


def logs(root) -> Path:
    return data(root) / "logs"


def projects(root) -> Path:
    return data(root) / "Проекты"
