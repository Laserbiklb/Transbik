#pragma once
#include <QDir>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QQuickItem>
#include "core/Comfy.h"
#include "core/Project.h"
#include "engine/CvLike.h"
#include "engine/Layer.h"
#include "engine/Export.h"
#include "PhraseList.h"
#include "core/ModelApi.h"
#include <atomic>
#include <memory>
#include <QAbstractListModel>
#include <QQmlEngine>
#include <QFutureWatcher>
#include <QTimer>
#include <QRect>
#include <QSize>
#include <QSet>
#include <QMap>

class Settings;

// Открытая глава: страницы, текущая страница и шаг, сохранение проекта.
// «Сохранить» (Ctrl+S) и автосохранение пишут только проект.
class Chapter : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(bool isOpen READ isOpen NOTIFY openChanged)
    Q_PROPERTY(QString name READ name NOTIFY openChanged)
    Q_PROPERTY(int pageCount READ pageCount NOTIFY openChanged)
    Q_PROPERTY(int page READ page WRITE setPage NOTIFY pageChanged)          // с нуля
    Q_PROPERTY(QString pagePath READ pagePath NOTIFY pageChanged)
    Q_PROPERTY(int step READ step WRITE setStep NOTIFY stepChanged)          // 1…4
    Q_PROPERTY(QString saveState READ saveState NOTIFY saveStateChanged)     // saved | dirty | saving
    // ---- Шаг 1 «Найти текст» ----
    Q_PROPERTY(PhraseList *pagePhrases READ pagePhrases CONSTANT)            // фразы открытой страницы
    Q_PROPERTY(int phraseCount READ phraseCount NOTIFY phrasesChanged)       // фраз на главе
    Q_PROPERTY(int searchedPages READ searchedPages NOTIFY phrasesChanged)   // страниц, где уже искали
    Q_PROPERTY(int newPages READ newPages NOTIFY phrasesChanged)             // где ещё не искали или файл изменился
    Q_PROPERTY(int selected READ selected WRITE setSelected NOTIFY selectedChanged) // номер выбранной фразы, 0 — нет
    Q_PROPERTY(QString sfx READ sfx WRITE setSfx NOTIFY sfxChanged)          // звуки: translate | erase | skip
    // ---- Работа (полоса внизу окна) ----
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString busyTitle READ busyTitle NOTIFY busyChanged)          // «Поиск текста · стр. 5 из 12»
    Q_PROPERTY(int busyDone READ busyDone NOTIFY busyChanged)
    Q_PROPERTY(int busyTotal READ busyTotal NOTIFY busyChanged)
    Q_PROPERTY(QString busyEta READ busyEta NOTIFY busyChanged)              // «осталось ≈ 40 с»
    Q_PROPERTY(QString device READ device NOTIFY busyChanged)                // кто считает: «видеокарта», «процессор»
    Q_PROPERTY(QString message READ message NOTIFY messageChanged)          // последнее сообщение внизу слева
    Q_PROPERTY(bool messageOk READ messageOk NOTIFY messageChanged)          // сообщение об успехе (галочка)
    Q_PROPERTY(int nextNumber READ nextNumber NOTIFY phrasesChanged)         // номер, который получит новая фраза
    Q_PROPERTY(QSize pageSize READ pageSize NOTIFY pageChanged)              // размер открытой страницы в точках картинки
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY historyChanged)
    // ---- Шаг 2 «Перевод» ----
    Q_PROPERTY(PhraseList *allPhrases READ allPhrases CONSTANT)              // все фразы главы — таблица перевода
    Q_PROPERTY(int toTranslate READ toTranslate NOTIFY phrasesChanged)       // фраз, которым нужен перевод
    Q_PROPERTY(int untranslated READ untranslated NOTIFY phrasesChanged)     // из них без перевода
    Q_PROPERTY(QStringList parts READ parts NOTIFY partsChanged)             // «Часть 1 из 2 · стр. 1–10 · 37 фраз»
    Q_PROPERTY(int part READ part WRITE setPart NOTIFY partsChanged)         // выбранная часть, с нуля
    Q_PROPERTY(QVariantMap pasted READ pasted NOTIFY pastedChanged)          // итог последней вставки (пусто — нет)
    Q_PROPERTY(bool canUndoPaste READ canUndoPaste NOTIFY pastedChanged)
    Q_PROPERTY(QString shiftNote READ shiftNote NOTIFY shiftNoteChanged)     // «перевод съехал» на открытой странице
    // Проверка ошибок в переводе: включена ли (настройка spell/on), сколько ошибок в главе и их список
    // [{n, page, o, l, word, fix, kind, what}] — по номерам фраз
    Q_PROPERTY(bool spellOn READ spellOn NOTIFY spellChanged)
    Q_PROPERTY(int spellCount READ spellCount NOTIFY spellChanged)
    Q_PROPERTY(QVariantList spellList READ spellList NOTIFY spellChanged)
    // Перевод моделью: связь ({name, status: unknown|checking|ok|error, line, error}), части
    // ([{title, sub, state: ""|wait|work|done|error}]), сколько фраз и страниц возьмёт «Перевести моделью»
    Q_PROPERTY(QVariantMap modelState READ modelState NOTIFY modelChanged)
    Q_PROPERTY(QVariantList modelParts READ modelParts NOTIFY modelChanged)
    Q_PROPERTY(int modelTodo READ modelTodo NOTIFY modelChanged)
    Q_PROPERTY(int modelTodoPages READ modelTodoPages NOTIFY modelChanged)
    Q_PROPERTY(bool modelRunning READ modelRunning NOTIFY modelChanged)
    Q_PROPERTY(QString method READ method WRITE setMethod NOTIFY methodChanged)   // chatgpt | model (настройка translate/method)
    // «Найти и заменить»: показанное совпадение {n, o, l, original} — подсвечивается в поле фразы
    Q_PROPERTY(QVariantMap findMark READ findMark WRITE setFindMark NOTIFY findMarkChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY historyChanged)
    // ---- Шаг 3 «Результат» ----
    Q_PROPERTY(QString view READ view WRITE setView NOTIFY viewChanged)          // original | clean | ready | compare
    Q_PROPERTY(bool running READ running NOTIFY busyChanged)                     // идёт «Старт»
    Q_PROPERTY(bool brushWorking READ brushWorking NOTIFY brushWorkingChanged)  // мазок кисти ещё считается (умная заливка)
    Q_PROPERTY(bool samWorking READ samWorking NOTIFY samChanged)               // «По объекту»: нейросеть ищет контур
    Q_PROPERTY(QVariantMap qwenPiece READ qwenPiece NOTIFY busyChanged)         // кусок, который Qwen стирает сейчас (на странице)
    // Qwen заранее: "" — нет; starting — ComfyUI запускается; warming — Qwen загружается; ready — уже загружен
    Q_PROPERTY(QString warm READ warm NOTIFY warmChanged)
    Q_PROPERTY(QString cleanerLabel READ cleanerLabel NOTIFY cleanerChanged)    // «Qwen · Обычно» или «LaMa» — на кнопке «Чистка: …»
    Q_PROPERTY(QRectF samBox READ samBox NOTIFY samChanged)                     // …в этой рамке (точки страницы)
    Q_PROPERTY(int toStart READ toStart NOTIFY resultChanged)                    // страниц, которые сделает «Старт»
    Q_PROPERTY(QVariantMap pageResult READ pageResult NOTIFY resultChanged)      // открытая страница после «Старт»
    Q_PROPERTY(QVariantList runLog READ runLog NOTIFY logChanged)                // ход работы: [{time, text, kind}], новые — в конце
    // Форматы готовых файлов главы: png, jpg, webp, psd, jpgQuality, webpQuality, webpLossless, limitOn, limitMb, psdOriginal
    Q_PROPERTY(QVariantMap output READ outputMap NOTIFY outputChanged)
    // Глава только что создана: форматы ещё не выбраны (окно «Новая глава»)
    Q_PROPERTY(bool askFormats READ askFormats NOTIFY outputChanged)
    Q_PROPERTY(QString folderPath READ folderPath NOTIFY outputChanged)          // папка главы (как пишет Windows)
    Q_PROPERTY(int releaseCount READ releaseCount NOTIFY resultChanged)          // страниц, которые «Релиз» запишет заново
    Q_PROPERTY(QVariantList messages READ messages NOTIFY messagesChanged)       // «Сообщения»: [{time, text, kind, hint}], новые — в начале
    Q_PROPERTY(bool messageError READ messageError NOTIFY messageChanged)        // сообщение внизу — об ошибке (красное)
public:
    enum Role { NumberRole = Qt::UserRole + 1, ThumbRole, StateRole, DoneRole };   // state: "" | waiting | working;
                                                                                    // done: "" | ok | warn | error | stale — значок на миниатюре
    static Chapter *instance();
    static Chapter *create(QQmlEngine *, QJSEngine *);
    void init(Settings *settings);

    int rowCount(const QModelIndex & = {}) const override { return int(m_pages.size()); }
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    bool isOpen() const { return m_project.isOpen(); }
    QString name() const { return m_name; }
    int pageCount() const { return int(m_pages.size()); }
    int page() const { return m_page; }
    void setPage(int p);
    QString pagePath() const { return m_pages.value(m_page); }
    int step() const { return m_step; }
    void setStep(int s);
    QString saveState() const { return m_saving ? QStringLiteral("saving") : m_dirty ? QStringLiteral("dirty") : QStringLiteral("saved"); }

    // Пусто — открыта; иначе что не так. Глава открывается с того же места: та же страница и шаг.
    Q_INVOKABLE QString open(const QString &id, const QString &folder);
    Q_INVOKABLE void close();
    Q_INVOKABLE bool save();
    Q_INVOKABLE void showFolder(); // открыть в Проводнике папку, где лежит комикс

    PhraseList *pagePhrases() { return &m_pagePhrases; }
    int phraseCount() const { return int(m_phrases.size()); }
    int searchedPages() const;
    int newPages() const;
    int selected() const { return m_selected; }
    void setSelected(int n);
    QString sfx() const { return m_sfx; }
    void setSfx(const QString &v);
    bool busy() const { return m_busy; }
    QString warm() const { return m_warm; }
    QString busyTitle() const { return m_busyTitle; }
    int busyDone() const { return m_busyDone; }
    int busyTotal() const { return m_busyTotal; }
    QString busyEta() const { return m_busyEta; }
    QString device() const { return m_device; }
    QString message() const { return m_message; }
    bool messageOk() const { return m_messageOk; }
    bool canUndo() const { return !m_undo.isEmpty() && !m_busy; }
    // ---- Шаг 3 «Результат» ----
    QString view() const { return m_view; }
    void setView(const QString &v);
    bool running() const { return m_busy && m_busyKind == QLatin1String("start"); }
    int toStart() const;
    QVariantMap pageResult() const;
    QVariantList runLog() const { return m_runLog; }
    QVariantList messages() const { return m_messages; }
    bool messageError() const { return m_messageError; }
    Q_INVOKABLE void clearMessages();
    // «Старт»: стереть английский и вставить перевод на страницах, которые ещё не готовы или устарели. Пусто — началось
    Q_INVOKABLE QString start();
    // «Старт» понадобится умная заливка LaMa, а её нет: спросить, скачать ли (до start)
    Q_INVOKABLE bool needsLama() const;
    // Чего не хватает перед «Старт»: "" — всё есть; lama — умной заливки (выбрана она или Qwen без NVIDIA);
    // comfy — ComfyUI или модели Qwen (и LaMa нет); nvidia — Qwen выбран, а видеокарты NVIDIA нет
    Q_INVOKABLE QString startNeeds() const;
    // Кисти шага «Результат» (вид «Готовая»): kind — orig («Вернуть оригинал») или erase («Стереть»);
    // radius — точки страницы; points — [[x, y], …] в точках страницы. Возвращает "" или что не так
    Q_INVOKABLE QString brushStroke(const QString &kind, double radius, const QVariantList &points);
    Q_INVOKABLE bool brushCan() const;          // на этой странице можно рисовать кистью (после «Старт»)
    // «По объекту»: рамка x, y, w, h (точки страницы) — SAM найдёт контур, кисть kind сработает по нему (в фоне,
    // итог — brushObjectDone). Сразу: "" — ищет; small — рамка меньше 4 × 4; sam — модели нет, начала качаться;
    // иначе — что не так
    Q_INVOKABLE QString brushObject(const QString &kind, double x, double y, double w, double h);
    bool samWorking() const { return m_samWorking; }
    QVariantMap qwenPiece() const { return m_qwenPiece; }
    QString cleanerLabel() const;
    QRectF samBox() const { return m_samBox; }
    bool brushWorking() const { return m_brushJobs > 0; }
    Q_INVOKABLE QVariantMap phraseResultOf(int n) const;   // итог «Старт» для фразы n (для проверок)
    // «Перерисовать» — вставить перевод на открытой странице заново; «Стереть заново» — и чистка заново
    Q_INVOKABLE QString redraw(bool erase);
    // «Переделать все страницы заново» (настройки главы): стереть и вставить перевод на всех страницах, даже готовых
    Q_INVOKABLE QString redoAll();
    Q_INVOKABLE QString fontName(const QString &kind) const;   // шрифт главы (dialog | sfx) — имя для показа
    // Показать страницу в выбранном виде: слои документа страницы поверх оригинала (элемент — PageView)
    Q_INVOKABLE void showLayers(QQuickItem *pageView);
    // «Релиз»: записать готовые файлы (новые и изменённые страницы) в папку комикса\Transbik\Готово. Пусто — началось
    Q_INVOKABLE QString release();
    int releaseCount() const;
    // ---- Форматы готовых файлов (ChapterOutput.cpp) ----
    struct Output {
        bool png = true, jpg = false, webp = false, psd = true;
        int jpgQuality = 90, webpQuality = 90;
        bool webpLossless = false;
        bool limitOn = false;
        double limitMb = 5;             // предел веса файла, МБ
        bool psdOriginal = false;       // в PSD — «Оригинал» скрытым слоем
        QVariantMap toMap() const;
        static Output fromMap(const QVariantMap &m);
        static Output fromMap(const QVariantMap &m, const Output &base);
        QList<Export::Options> formats() const;   // PNG, JPG, WebP — с пределом веса
    };
    static Output outputDefaults(Settings *s);    // умолчания для новых глав (настройки «Готовые файлы»)
    Output output() const;
    QVariantMap outputMap() const { return output().toMap(); }
    bool askFormats() const { return isOpen() && m_askFormats; }
    QString folderPath() const { return QDir::toNativeSeparators(m_folder); }
    // Форматы этой главы; remember — ещё и умолчанием для новых глав (окно «Новая глава» предлагает прошлый выбор)
    Q_INVOKABLE void setOutput(const QVariantMap &m, bool remember = false);
    Q_INVOKABLE QVariantMap outputDefaultsMap() const { return outputDefaults(m_settings).toMap(); }
    Q_INVOKABLE QStringList readyFiles() const;
    Q_INVOKABLE void openReadyDir() const;
    // «Собрать zip» (меню у «Релиз»): форматы, включённые у главы (png, jpg, webp, psd), — подменю
    Q_INVOKABLE QStringList zipFormats() const;
    // Собрать zip из того, что лежит в «Готово», в формате ext; ответ — zipFinished. Пусто — пошло, иначе что не так
    Q_INVOKABLE QString buildZip(const QString &ext);
    // «Релиз и zip»: сначала записать готовые файлы, потом собрать
    Q_INVOKABLE QString releaseAndZip(const QString &ext);        // «Папка с готовыми»: «Готово» в Проводнике (нет — создать)
    // Предел веса: сжать страницы главы (оригиналы) в выбранных форматах с пределом и сравнить с файлом без предела —
    // в фоне; ответ — limitEstimated({total, slight, strong}: сколько страниц станут немного / заметно хуже)
    Q_INVOKABLE void estimateLimit(const QVariantMap &output);   // что лежит в «Готово» (имена файлов)
    QString readyDir() const;
    bool canRedo() const { return !m_redo.isEmpty() && !m_busy; }

    // Найти текст: everything — на всех страницах заново (номера с нуля); иначе только там, где ещё не искали
    // или файл изменился (у найденных фраз номера не меняются, новые получают следующие свободные).
    // Пусто — работа началась; иначе — почему нет.
    Q_INVOKABLE QString findText(bool everything);
    Q_INVOKABLE void stop();
    // Ctrl+Z / Ctrl+Shift+Z: поиск — один шаг истории (глава как до поиска, со старыми номерами)
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    // Правка фразы: текст оригинала и тип (dialog | sfx | skip)
    Q_INVOKABLE void setPhraseText(int n, const QString &text);
    Q_INVOKABLE void setPhraseKind(int n, const QString &kind);
    Q_INVOKABLE void selectNext(int step);   // соседняя фраза главы по номеру (переходит на её страницу)
    // Рамки (точки картинки открытой страницы). Рамка не меньше 8 × 8 и не за краем страницы.
    // Текст в новой рамке перечитывается в фоне; тип фразы не меняется; не прочиталось — текст прежний.
    // Пусто — принято; "models" — нет моделей; иначе — почему нет.
    Q_INVOKABLE QString setPhraseBox(int n, int x, int y, int w, int h);
    // Новая фраза: следующий свободный номер главы (самый большой + 1), в конец списка страницы, текст читается в фоне
    // (не прочиталось — «?»). Пусто — добавлена; "small" — рамка меньше 8 × 8; "models" — нет моделей.
    Q_INVOKABLE QString addPhrase(int x, int y, int w, int h);
    // Удалить фразу: номера остальных не меняются (дыра остаётся). Ctrl+Z вернёт.
    Q_INVOKABLE void removePhrase(int n);
    // Моделей нет: поиск начнётся сам, когда они скачаются (everything — как у findText)
    Q_INVOKABLE void findWhenReady(bool everything);
    // Скачивание моделей кончилось: ok — прочитать рамки, ждавшие моделей, и начать отложенный поиск;
    // иначе — ждавшие рамки остаются с прежним текстом (новые — «?»), поиск не начинается
    // message — что сказать внизу окна (скачано, остановлено, ошибка)
    Q_INVOKABLE void modelsDone(bool ok, const QString &message);
    // Дополнение CUDA скачано (или нет, или «Не сейчас»): сказать и начать отложенный поиск
    Q_INVOKABLE void cudaDone(bool ok, const QString &message);

    // ---- Шаг 2 «Перевод» ----
    PhraseList *allPhrases() { return &m_allPhrases; }
    int toTranslate() const;
    int untranslated() const;
    QStringList parts() const;
    int part() const { return m_part; }
    void setPart(int p);
    QVariantMap pasted() const { return m_pasted; }
    bool canUndoPaste() const { return !m_pasteUndo.isEmpty() && !m_busy; }
    QString shiftNote() const;
    bool spellOn() const;
    int spellCount() const { return int(m_spellList.size()); }
    QVariantList spellList() const { return m_spellList; }
    // Исправить ошибку вариантом: в переводе фразы n знаки [o, o+l) заменяются на fix (одна правка — один шаг Ctrl+Z)
    Q_INVOKABLE void applyFix(int n, int o, int l, const QString &fix);
    // «Пропустить это слово везде» — в свой словарь (настройка spell/words)
    Q_INVOKABLE void ignoreWord(const QString &word);
    // Ошибка из списка «Ошибки в главе»: открыть страницу фразы, выбрать её, подсказка внизу
    Q_INVOKABLE void showSpellError(int n, const QString &word);
    QVariantMap modelState() const { return m_modelState; }
    QVariantList modelParts() const;
    int modelTodo() const;
    int modelTodoPages() const;
    bool modelRunning() const { return m_modelRunning; }
    QString method() const;
    void setMethod(const QString &m);
    Q_INVOKABLE void checkModel();              // связь с моделью (адрес и ключ — из настроек)
    Q_INVOKABLE QString translateModel();       // «Перевести моделью»: фразы без перевода; пусто — началось
    // «Найти и заменить»: совпадения [{n, page, o, l}] по порядку чтения главы (или открытой страницы)
    Q_INVOKABLE QVariantList findMatches(const QString &query, bool original, bool pageOnly, bool matchCase, bool wholeWord) const;
    // Заменить совпадения в переводе одним шагом отмены; сколько заменено
    Q_INVOKABLE int replaceMatches(const QVariantList &matches, const QString &with, const QString &query);
    QVariantMap findMark() const { return m_findMark; }
    void setFindMark(const QVariantMap &m) { if (m != m_findMark) { m_findMark = m; emit findMarkChanged(); } }
    Q_INVOKABLE void showMessage(const QString &text) { setMessage(text); }
    // Текст для ChatGPT — в буфер обмена: выбранная часть или (onlyMissing) все фразы без перевода одной частью.
    // Внизу окна — что скопировано. Пусто — скопировано; иначе почему нет.
    Q_INVOKABLE QString copyText(bool onlyMissing);
    // «Принять перевод»: разложить ответ ChatGPT по номерам. Итог — в pasted. Один шаг истории (Ctrl+Z).
    Q_INVOKABLE void pasteAnswer(const QString &answer);
    // «Отменить вставку»: вернуть перевод, который был до последней вставки
    Q_INVOKABLE void undoPaste();
    // Перевод фразы из поля: пробелы по краям убираются, переносы строк остаются
    Q_INVOKABLE void setTranslation(int n, const QString &text);
    Q_INVOKABLE void showNumbered();
#ifdef TRANSBIK_DEV
    // Проверка окна: фразы как в макете шага «Перевод» (48 фраз на 12 стр.); возвращает ответ ChatGPT для части 1 без № 12.
    // part2 — часть 2 (№ 38–48) уже переведена
    Q_INVOKABLE QString devTranslateDemo(bool part2);
    // Проверка кистей: цвета точек [[x, y], …] страницы в виде «Чистая» (чистая страница с мазками) — [[r, g, b], …]
    Q_INVOKABLE QVariantList devCleanPixels(const QVariantList &points) const;
#endif   // открыть папку с картинками «С номерами»
    int nextNumber() const;
    QSize pageSize() const;

signals:

    void needCuda();   // показать предложение CUDA (поиск ждёт ответа)
    void openChanged();
    void pageChanged();
    void stepChanged();
    void saveStateChanged();
    void phrasesChanged();
    void selectedChanged();
    void sfxChanged();
    void busyChanged();
    void messageChanged();
    void historyChanged();
    void partsChanged();
    void pastedChanged();
    void shiftNoteChanged();
    void spellChanged();
    void modelChanged();
    void methodChanged();
    void findMarkChanged();
    void viewChanged();
    void outputChanged();
    void limitEstimated(const QVariantMap &result);
    void zipFinished(bool ok, const QString &text);
    void resultChanged();   // документы страниц после «Старт»: значки, состояние фраз, показ
    void brushWorkingChanged();
    void brushDone();       // все мазки посчитаны и на странице
    void samChanged();
    void cleanerChanged();
    void warmChanged();
    void brushObjectDone(const QString &error);   // «По объекту» закончил: "" — мазок добавлен, иначе что не так
    void logChanged();
    void messagesChanged();

private:
    explicit Chapter(QObject *parent = nullptr);
    void touch();
    void applyAutosave();
    Settings *m_settings = nullptr;
    Project m_project;
    QString m_id, m_name, m_folder;
    QStringList m_pages;
    int m_page = 0, m_step = 1;
    bool m_dirty = false, m_saving = false, m_afterEach = false;
    QTimer m_autosave, m_place;
    void savePlace();
    // Отпечатки страниц считаются в фоне после открытия — по ним глава узнаётся, если папку перенесут
    struct Prints { QString id; QList<Project::Page> pages; };
    void startPrints(const QList<Project::Page> &pages);
    QFutureWatcher<Prints> m_prints;

    // ---- Фразы ----
    QStringList m_pids;                         // pid каждой страницы, по порядку
    QList<Project::Phrase> m_phrases;           // все фразы главы
    QList<Project::Searched> m_searched;
    PhraseList m_pagePhrases;
    int m_selected = 0;
    QString m_sfx = QStringLiteral("translate");
    void refreshPage(bool refilter = false);   // refilter — заново решить, какие фразы видны при «Без перевода»
    void phrasesEdited();                       // фразы поменялись: страница, счётчики, «есть несохранённое»
    QList<Project::Phrase> pagePhraseList(int page) const;
    // ---- Перевод ----
    PhraseList m_allPhrases;
    int m_part = 0;
    QMap<int, QString> m_pasteUndo;             // прежний перевод фраз, изменённых последней вставкой (хранится в проекте)
    QVariantMap m_pasted;
    QSet<int> m_copied;                         // номера последнего скопированного текста (хранится в проекте)
    QString m_copiedName;                       // «части 2» или «текста „Только без перевода“»
    QSet<int> m_foreign;                        // последняя вставка: фразы получили строки не из скопированного текста
    // Перевод моделью
    struct ModelRun;
    std::shared_ptr<ModelRun> m_run;
    QVariantList m_runParts;                    // части последнего перевода и что с ними
    bool m_modelRunning = false;
    QVariantMap m_modelState;
    ModelClient *m_model = nullptr, *m_modelCheck = nullptr;
    QList<QList<ModelApi::Page>> modelBatches() const;
    void modelNext();
    void modelAnswered(bool ok, const QString &text, const QString &error);
    void modelFinish(const QString &error, bool stopped = false);
    void setWorking(const QSet<int> &numbers);
    QVariantMap m_findMark;
    // Проверка ошибок
    QVariantList m_spellList;
    QTimer m_spellTimer;                        // перевод поменялся — проверить (один раз за цикл событий)
    void spellRefresh();
    QVariantList errorsOf(const Project::Phrase &p) const;
    bool sfxTranslate() const { return m_sfx == QLatin1String("translate"); }
    int perPart() const;
    QList<QList<int>> partPages() const;        // индексы страниц каждой части
    void translationEdited(bool refilter = false);
    void clearPasted();
    // История (фразы с переводом; данные для «Отменить вставку» — вместе с ними)
    // docs — документы страниц до шага («Старт»): pid → JSON, пусто — документа не было
    struct Snapshot { QList<Project::Phrase> phrases; QList<Project::Searched> searched; QString label; QMap<int, QString> pasteUndo;
                      QHash<QString, QByteArray> docs; };
    QList<Snapshot> m_undo, m_redo;
    int phraseIndex(int n) const;
    void remember(const QString &label);
    void restore(const Snapshot &s);
    // Работа в фоне
    bool m_busy = false;
    QString m_busyTitle, m_busyEta, m_device, m_message;
    bool m_messageOk = false;
    int m_busyDone = 0, m_busyTotal = 0;
    std::shared_ptr<std::atomic_bool> m_cancel;
    QHash<int, QString> m_pageState;            // номер страницы → waiting | working
    quint64 m_job = 0;
    // ---- Чтение текста в рамке, поставленной человеком ----
    // Модель чтения живёт 2 минуты после последнего чтения: правка нескольких рамок подряд — без загрузки заново
    struct ReadJob { int n; QString pid, path, cls; QRect box; QString before; bool fresh; };
    struct Reader;
    std::shared_ptr<Reader> m_reader;
    QTimer m_readerIdle;
    QHash<int, int> m_readingCount;             // номер фразы → сколько чтений её рамки ещё идёт
    QSet<int> m_fresh;                          // добавленные, у которых текст ещё не прочитан
    quint64 m_readEpoch = 0;
    QList<ReadJob> m_waiting;                   // ждут моделей
    int m_findPending = -1;                     // -1 — нет; 0 — «Найти на новых»; 1 — «Искать заново»
    void startPendingFind();                    // меняется при закрытии главы и поиске: старые чтения не применяются
    QString startRead(const ReadJob &job);
    void readDone(const ReadJob &job, const QString &text, const QString &orient, double score, bool simple, bool ok);
    QRect clampBox(int x, int y, int w, int h) const;
    QSet<int> readingSet() const;
    // ---- Картинки «С номерами» (папка комикса\Transbik\С номерами) ----
    // После поиска и каждой правки (через секунду тишины) в фоне перерисовываются страницы, у которых поменялись
    // рамки, номера или сам файл; картинки страниц, которых нет в главе (или где не искали), удаляются.
    QTimer m_numTimer;
    QHash<QString, QString> m_numSig;           // pid → отпечаток нарисованного (хранится в проекте)
    QSet<QString> m_numOwn;                     // имена картинок, которые записал сам Transbik 2: удаляются только они
                                                // (папка общая со старым Transbik — его картинки не трогаем)
    bool m_numBusy = false, m_numAgain = false, m_numFailShown = false;
    QByteArray m_numFont;
    void writeNumbered();
public:
    Q_INVOKABLE QString numberedDir() const;    // где лежат картинки «С номерами»
private:
    void setMessage(const QString &text, bool ok = false);
    void setBusy(bool on, const QString &title = {});
    void pageStateChanged(int page);
    QString m_busyKind;                         // что за работа: find | start | …
    // ---- Шаг 3 «Результат» (ChapterResult.cpp) ----
    QString m_view = QStringLiteral("ready");
    QHash<QString, QJsonObject> m_info;         // pid → сведения «Старт» из документа страницы (info)
    QVariantList m_runLog;
    QVariantList m_messages;
    bool m_messageError = false;
    // kind: ok | warn | error | info; hint — «Что сделать: …»
    void addMessage(const QString &text, const QString &kind, const QString &hint = {});
    QHash<int, QString> m_phraseRun;            // во время «Старт»: номер фразы → working | done
    QString m_shownKey;                         // что сейчас положено на страницу (pid, вид, документ) — не класть заново
    QPointer<QQuickItem> m_shownView;
    void logRun(const QString &text, const QString &kind = {});
    void loadInfo();                            // сведения всех страниц из проекта (при открытии)
    struct StartJob;
    QString runStart(const QList<int> &pages, bool forceClean, bool forceAll, const QString &label);
    bool pageStale(int page) const;             // есть что стирать, и страница не сделана с теми же фразами и настройками
    bool pageWaits(int page) const;             // сделана, но фразы ждут чистки нейросетью
    bool lamaCan() const;                       // LaMa на месте или качается
    bool needsHard() const;
    // Кисти: слой «Кисти» — итог мазков ops на чистой странице (в фоне можно); пусто — мазки ничего не поменяли
    static Layer brushLayerOf(const CvLike::Rgb &orig, const CvLike::Rgb &clean, const QJsonArray &ops);
    void brushRefresh(const QString &pid);      // пересчитать слой «Кисти», если он не про нынешние мазки
    static QByteArray brushSig(const QJsonArray &ops);   // отпечаток списка мазков (слой «Кисти» — про него)
    // ---- Qwen в ComfyUI (ChapterQwen.cpp) ----
    struct QwenSetup {
        bool on = false;               // текст поверх рисунка стирает Qwen (иначе LaMa)
        bool wanted = false;           // выбран Qwen («Чистка и вставка»)
        bool ready = false;            // есть чем: ComfyUI и модель (или адрес ComfyUI)
        QString server;                // адрес ComfyUI
        Comfy::Settings settings;
        QString speed;                 // fast | normal | quality
        QJsonObject exported;          // свой workflow (data\qwen_api.json)
        QString log;                   // журнал ComfyUI (шаги Qwen)
        QString cache, work;           // запомненные куски и рабочая папка
        QString comfyDir;              // папка другой установки ComfyUI (настройки); пусто — свой
        // где работает ComfyUI: узнаётся при первом задании (адрес из настроек отвечает, свой уже запущен — или
        // программа запускает свой); общее для всех копий настройки одного «Старт»
        struct Server {
            QString url, log, error, fatal;      // fatal — граф не принят: остальным то же
            bool tried = false;
            std::function<void(const QString &)> say;   // строка в «Ход последней работы» (из фона)
        };
        ModelApi::Config lm;           // адрес и ключ «Перевод моделью» (LM Studio): выгрузить модель перед Qwen
        std::shared_ptr<Server> live = std::make_shared<Server>();
    };
    QwenSetup qwenSetup() const;
    QString hardCleanerSig() const;     // чем стирается текст поверх рисунка — в отпечатке чистки
    // ход Qwen: что стирает («кусок 1 из 2», «вся страница», «лист 1 из 2: …»), где на странице, шаг, секунд
    using QwenTick = std::function<void(const QString &, const QRect &, Comfy::Step, double)>;
    // Найти или запустить ComfyUI для задания (в фоне). false — error в q.live->error
    static bool qwenServer(const QwenSetup &q, const QwenTick &tick, const std::shared_ptr<std::atomic_bool> &cancel);
    static void qwenFreeLm(const QwenSetup &q);
    // Прогрев: пока перевод вставлен, а «Старт» не нажат, — запустить ComfyUI и раз прогнать Qwen на крошечной
    // картинке, чтобы на «Старт» модели были уже в памяти. Проверяется каждые 5 с
    void warmTick();
    void warmStop(bool quit);           // «Старт» — прервать задание прогрева; quit — ещё и запуск ComfyUI (закрытие главы)
    void setWarm(const QString &s) { if (m_warm != s) { m_warm = s; emit warmChanged(); } }
    QString warmKey(const QwenSetup &q) const;
    QTimer m_warmTimer;
    bool m_askFormats = false;
    QString m_zipAfter;                 // «Релиз и zip»: после «Релиз» собрать zip в этом формате
    quint64 m_limitJob = 0;
    struct LimitCache;
    std::shared_ptr<LimitCache> m_limitCache;
    QString m_warm, m_warmKey, m_warmFailKey;
    bool m_warming = false;
    std::shared_ptr<std::atomic_bool> m_warmCancel, m_warmQuit;
    // ComfyUI, который считает для «Старт» и прогрева: при закрытии главы (и программы) задание прерывается сразу,
    // не дожидаясь фона (чужой ComfyUI иначе досчитал бы его зря)
    std::shared_ptr<QwenSetup::Server> m_qwenLive, m_warmLive;
    struct QwenPage { int page; QString path; CvLike::Rgb orig; QList<QRect> boxes; };
    static QString qwenCropFile(const QwenSetup &q, const QString &pagePath, const QRect &rect, int r);
    // страница после Qwen (куски или целиком); пусто — error
    static CvLike::Rgb qwenNet(const QwenSetup &q, const QString &pagePath, const CvLike::Rgb &orig, const QList<QRect> &boxes,
                               const QwenTick &tick, const std::shared_ptr<std::atomic_bool> &cancel, QString *error);
    // общие листы: мелкие куски с разных страниц за один запуск; "" — сделано (или нечего), иначе — что остановило
    static QString qwenSheets(const QwenSetup &q, int count, const std::function<QwenPage(int)> &pageAt, const QwenTick &tick,
                              const std::shared_ptr<std::atomic_bool> &cancel, const std::function<void(const QString &)> &log);
    QVariantMap m_qwenPiece;            // что стирает Qwen сейчас: page, x, y, w, h, label
    int m_brushJobs = 0;
    QString addStroke(const QString &pid, const QJsonObject &op);
    bool m_samWorking = false;
    QRectF m_samBox;
    std::shared_ptr<std::atomic_int> m_lamaState;   // для идущего «Старт»: 2 — LaMa есть, 1 — качается, 0 — нет, 3 — не скачалась
    QByteArray cleanSig(int page) const;        // отпечаток того, от чего зависит чистка страницы
    QByteArray renderSig(int page) const;       // … и вставка перевода
    QString doneOf(int page) const;             // значок миниатюры
    QVariantMap phraseResult(const Project::Phrase &p) const;
    QString fontFor(const QString &kind) const;
    struct ReleasePlan;
    ReleasePlan releasePlan() const;
    void resultRefresh();
};
