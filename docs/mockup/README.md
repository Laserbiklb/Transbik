# Макет Transbik 2

Копия холста «Transbik 2 — макет» (claude.ai, версия 1797379402-61c3, 16.12.2026). Перенесена в репозиторий 17.12.2026, чтобы вкладка Code видела макет.

- `png/<Экран>.png` — картинка экрана 1440×900 (у «Обзора» 1440×1500), снята в Chrome. По ней сверять программу: `tools/compare.py docs/mockup/png/<Экран>.png снимок.png итог.png`.
- `<Экран>.dc.html` — исходник экрана: все надписи, размеры, цвета, состояния. Сам по себе в браузере не открывается (нужен `support.js` редактора холста, его в репозитории нет) — читать как текст.
- `canvas.json` — оглавление холста: разделы и порядок экранов.

Картинка показывает экран в одном состоянии. Если у экрана несколько состояний (наведение, открытое меню и т. п.), они описаны в его `.dc.html`. Если чего-то не видно ни на картинке, ни в исходнике — спросить Дмитрия, не придумывать.

Макет правится на холсте в чатах claude.ai (там его редактор). После каждой правки холст заново переносится сюда — и `.dc.html`, и `png` — одним коммитом. В Code макет только читается, сам не меняется.


## Обзор

- [Overview](png/Overview.png) — Список всех экранов

## Запуск и стартовый экран

- [Splash](png/Splash.png) — Заставка при запуске
- [LaunchError](png/LaunchError.png) — Ошибка при запуске
- [Start](png/Start.png) — Стартовый экран — недавние главы
- [StartEmpty](png/StartEmpty.png) — Стартовый экран — пусто, первый запуск
- [StartUndo](png/StartUndo.png) — Глава убрана из списка — «Вернуть»
- [FolderPicker](png/FolderPicker.png) — Своё окно выбора папки
- [Relink](png/Relink.png) — Узнал перенесённую главу
- [Migrate](png/Migrate.png) — Переезд из старого Transbik
- [CloseBusy](png/CloseBusy.png) — Закрытие во время работы
- [Taskbar](png/Taskbar.png) — Панель задач и уведомления Windows

## Шаг 1 · Найти текст и манга

- [FindEmpty](png/FindEmpty.png) — Новая глава — до поиска
- [ModelsAsk](png/ModelsAsk.png) — Скачать модели — «что и сколько весит»
- [FindRunning](png/FindRunning.png) — Поиск идёт
- [Find](png/Find.png) — Найдено — правка фраз
- [FindAdd](png/FindAdd.png) — Добавить фразу рамкой
- [FindRedo](png/FindRedo.png) — «Искать заново» — предупреждение
- [CudaOffer](png/CudaOffer.png) — Предложение скачать CUDA
- [Manga](png/Manga.png) — Манга: справа налево, вертикальный текст
- [ChapterLang](png/ChapterLang.png) — Настройки открытой главы: язык, порядок, звуки

## Шаг 2 · Перевод

- [Translate](png/Translate.png) — Через ChatGPT
- [TranslateModel](png/TranslateModel.png) — Моделью — ход пачек
- [TranslateTable](png/TranslateTable.png) — Таблица всех фраз главы
- [TranslateWarn](png/TranslateWarn.png) — Итог вставки с предупреждением
- [SpellMenu](png/SpellMenu.png) — Ошибка: варианты по правой кнопке, список ошибок
- [FindReplace](png/FindReplace.png) — Найти и заменить (Ctrl+H)

## Шаг 3 · Результат

- [Main](png/Main.png) — Результат — правка фразы
- [ResultRunning](png/ResultRunning.png) — «Старт» идёт: чистка Qwen
- [ResultViews](png/ResultViews.png) — Виды: оригинал, чистая, сравнить
- [ResultBrushes](png/ResultBrushes.png) — Кисти: вернуть оригинал, стереть, по объекту
- [ResultMenu](png/ResultMenu.png) — Меню фразы и перспектива
- [ResultMulti](png/ResultMulti.png) — Несколько фраз сразу
- [Styles](png/Styles.png) — Стили текста
- [NoComfy](png/NoComfy.png) — Нет ComfyUI / нет NVIDIA

## Мастерская

- [Workshop](png/Workshop.png) — Кисть, слои, цвет
- [WorkshopText](png/WorkshopText.png) — Фраза и эффекты
- [WorkshopForm](png/WorkshopForm.png) — Изгиб и меню фразы
- [WsLetters](png/WsLetters.png) — Отдельные буквы
- [WsMesh](png/WsMesh.png) — Сетка и перспектива
- [WsTextEraser](png/WsTextEraser.png) — Ластик текста
- [WsSelect](png/WsSelect.png) — Выделение и «Заполнить»
- [WsPen](png/WsPen.png) — Перо
- [WsHeal](png/WsHeal.png) — Восстановление: точечная, штамп, заплатка
- [WsFill](png/WsFill.png) — Заливка и градиент
- [WsRetouch](png/WsRetouch.png) — Палец, размытие, резкость, осветлить, губка
- [WsShapes](png/WsShapes.png) — Фигуры
- [WsNewText](png/WsNewText.png) — Новая надпись и текст по контуру
- [WsImage](png/WsImage.png) — Картинка: фон, маска, коррекция
- [WsLayers](png/WsLayers.png) — Слои: группы, маски, обтравка, режимы
- [WsAdjust](png/WsAdjust.png) — Корректирующие слои и фильтры
- [WsTransform](png/WsTransform.png) — Трансформация и выравнивание
- [WsHistory](png/WsHistory.png) — История и снимки
- [WsView](png/WsView.png) — Линейки, направляющие, сетка, поворот, Tab
- [WsBrushes](png/WsBrushes.png) — Настройки кисти и «Мои кисти»
- [WsColor](png/WsColor.png) — Полная палитра цвета
- [WsQwenSfx](png/WsQwenSfx.png) — Qwen рисует звук

## Шрифты

- [Fonts](png/Fonts.png) — Меню шрифтов
- [FontField](png/FontField.png) — Поле шрифта — недавние
- [FontCatalog](png/FontCatalog.png) — Каталог — скачивание

## Готовые файлы, водяной знак, гифки

- [NewChapter](png/NewChapter.png) — Новая глава — форматы
- [Watermark](png/Watermark.png) — Водяной знак с предпросмотром
- [Zip](png/Zip.png) — «Собрать zip» и предупреждение
- [Gif](png/Gif.png) — Редактор гифки
- [GifSteps](png/GifSteps.png) — Гифка на шагах 1–3: лента кадров
- [GifSave](png/GifSave.png) — Сохранение гифок — одно окно

## Улучшение картинок

- [Enhance](png/Enhance.png) — Окно улучшения
- [EnhanceRun](png/EnhanceRun.png) — Улучшение идёт

## Настройки

- [Settings](png/Settings.png) — Перевод
- [SetSave](png/SetSave.png) — Сохранение
- [SetClean](png/SetClean.png) — Чистка и вставка
- [SetEnhance](png/SetEnhance.png) — Улучшение картинок
- [SetOutput](png/SetOutput.png) — Готовые файлы
- [SetView](png/SetView.png) — Вид и окно
- [SetWorkshop](png/SetWorkshop.png) — Мастерская
- [SetKeys](png/SetKeys.png) — Клавиши
- [SetNotify](png/SetNotify.png) — Уведомления
- [SetComfy](png/SetComfy.png) — ComfyUI и Qwen
- [SetModels](png/SetModels.png) — Модели и ускорение
- [SetDisk](png/SetDisk.png) — Место на диске
- [SetHelp](png/SetHelp.png) — Помощь

## Окна, сообщения, помощь

- [Messages](png/Messages.png) — Сообщения и ход работы
- [Report](png/Report.png) — Отчёт об ошибке
- [Confirm](png/Confirm.png) — Вопросы и подтверждения
- [Busy](png/Busy.png) — «Подожди, пока закончится работа»
- [GuideStep](png/GuideStep.png) — Гайд шага — окном, открылся сам
- [Guide](png/Guide.png) — Гайд мастерской — сбоку, 19 глав
- [Controls](png/Controls.png) — Все элементы управления
- [Notices](png/Notices.png) — Сообщения и предупреждения без своего экрана
