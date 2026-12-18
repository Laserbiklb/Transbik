#pragma once
#include <QString>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>

// Свой ComfyUI: программа сама запускает его в фоне (без окна), ждёт ответа и закрывает вместе с собой —
// даже при аварийном закрытии (Windows: задание Job с «убить вместе с родителем»; Linux: сигнал при смерти родителя).
// ComfyUI лежит в папке программы (comfy\ComfyUI, официальный portable), модели Qwen — в models\qwen,
// свои узлы — в comfy_nodes (часть программы). Журнал ComfyUI — data\logs\comfyui.log: по нему виден шаг Qwen.
// Можно указать папку другой установки ComfyUI (настройки) — тогда запускается она, с теми же моделями и узлами.
namespace ComfyServer {

struct Install {
    QString dir;          // папка ComfyUI (где main.py)
    QString python;       // его Python
    bool own = false;     // свой (в папке программы)
};
QString ownDir();         // папка программы\comfy
QString qwenModels();     // папка программы\models\qwen
QString nodesDir();       // свои узлы ComfyUI (папка программы\comfy_nodes)
QString logPath();        // журнал ComfyUI
// Установленный ComfyUI: указанная папка (pref, если там ComfyUI) или свой. Нет — nullopt
std::optional<Install> find(const QString &pref = {});

// Запустить и дождаться ответа (до 10 минут). Уже запущен программой и отвечает — сразу его адрес.
// tick — раз в 2 с (секунд от начала); cancel — «Стоп». Пусто — error (по-русски).
// Звать в фоне. Одновременно запускается один ComfyUI: второй вызов ждёт первого.
QString start(const QString &pref, const std::function<void(double)> &tick, const std::shared_ptr<std::atomic_bool> &cancel,
              QString *error);
QString runningUrl();     // адрес ComfyUI, который запустила программа и который ещё работает; пусто — нет
void stop();              // закрыть ComfyUI, если его запускала программа (при выходе)
}
