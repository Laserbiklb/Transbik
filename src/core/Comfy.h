#pragma once
#include <QJsonObject>
#include <QString>
#include <atomic>
#include <functional>

// Связь с ComfyUI: граф «Чистка папки Qwen» (тот же, что в старом Transbik, дословно), задание через API,
// ход Qwen по журналу ComfyUI («шаг 13 из 25»), ошибки ComfyUI понятным текстом, «Стоп».
namespace Comfy {

// Настройки графа (DEFAULTS старого Transbik; скорость и модель меняются в настройках «ComfyUI и Qwen»)
struct Settings {
    int resolution = 1536;
    int steps = 25;
    double cfg = 1.0;
    QString sampler = QStringLiteral("euler");
    QString scheduler = QStringLiteral("simple");
    double threshold = 0.07;
    int grow = 12;
    int blurRadius = 6;
    double blurSigma = 3.0;
    int cell = 48;
    double maxShift = 0.06;
    QString unet = QStringLiteral("qwen_image_2.1_int8_convrot.safetensors");
    QString clip = QStringLiteral("qwen3vl_8b_int8_convrot.safetensors");
    QString vae = QStringLiteral("qwen_image_2.1_vae_bf16.safetensors");
    QString prompt, negative;      // подсказка и антиподсказка (по умолчанию — как в старом Transbik)
    Settings();
};

// Граф «Чистка папки Qwen» в формате API: берёт первую картинку из папки folder, кладёт итог в folder/subfolder
QJsonObject buildPrompt(const QString &folder, const QString &subfolder, const Settings &s, qint64 seed);
// Свой workflow (Export API из ComfyUI): подставить папку, зерно и (если задан) resolution.
// Нет узлов «Страницы из папки» и «Сохранить в папку» — пусто и error.
QJsonObject patchExported(const QJsonObject &api, const QString &folder, const QString &subfolder, qint64 seed, int resolution,
                          QString *error);
// Проверить файл своего workflow перед тем, как взять его: пусто — годится (api — он сам), иначе что не так
QString checkExported(const QByteArray &json, QJsonObject *api);
// Ответ ComfyUI с ошибкой — понятным текстом (сообщение и ошибки узлов)
QString formatError(const QByteArray &body);

// Ход Qwen по журналу ComfyUI: полоска шагов «13/25 [06:20<08:25, 26.46s/it]» (последняя в тексте)
struct Step {
    int step = -1, total = 0;
    int eta = -1;            // секунд осталось; -1 — неизвестно
    bool ok() const { return step >= 0; }
};
Step parseStep(const QString &text);

// Задание для ComfyUI — в фоне (функции ждут ответа; звать не из окна)
struct Job {
    QString server;            // http://127.0.0.1:8188
    QString image;             // картинка, которую стереть
    QString work;              // рабочая папка: тут папка задания (копия картинки) и итог
    Settings settings;
    QJsonObject exported;      // свой workflow (пусто — граф программы)
    QString log;               // журнал ComfyUI, если его запускала программа (для «шаг 13 из 25»); пусто — шагов не видно
    // каждые 2 с: секунд от начала и шаг Qwen (если известен)
    std::function<void(double, Step)> tick;
    std::shared_ptr<std::atomic_bool> cancel;
};
// Стереть текст на картинке. Возвращает путь к итогу; пусто — error (по-русски; «Остановлено» — нажали «Стоп»)
QString run(const Job &job, QString *error);
// Отвечает ли ComfyUI по адресу (за 2 с)
bool alive(const QString &server);
// Прервать то, что ComfyUI считает сейчас
void interrupt(const QString &server);
// Выгрузить модели из памяти видеокарты (ComfyUI /free)
void freeMemory(const QString &server);
}
