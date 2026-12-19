cmake_minimum_required(VERSION 3.24)
project(Transbik2 VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
option(TRANSBIK_DEV "Ключи для проверок (снимок окна, действие при запуске)" OFF)

find_package(Qt6 6.11 REQUIRED COMPONENTS Core Gui GuiPrivate Sql Network Concurrent ShaderTools Quick QuickControls2 QuickShapes Test)
qt_standard_project_setup(REQUIRES 6.11)

# ---- Ядро без окна: его проверяют автотесты ----
qt_add_library(tbcore STATIC
    src/core/Paths.h src/core/Paths.cpp
    src/core/Log.h src/core/Log.cpp
    src/core/CrashDumps.h src/core/CrashDumps.cpp
    src/core/Settings.h src/core/Settings.cpp
    src/core/Download.h src/core/Download.cpp
    src/core/Comfy.h src/core/Comfy.cpp
    src/core/ComfyServer.h src/core/ComfyServer.cpp
    src/core/ComfySetup.h src/core/ComfySetup.cpp
    src/core/Cuda.h src/core/Cuda.cpp
    src/core/NaturalSort.h src/core/NaturalSort.cpp
    src/core/ChapterFolder.h src/core/ChapterFolder.cpp
    src/core/RecentStore.h src/core/RecentStore.cpp
    src/core/Thumbs.h src/core/Thumbs.cpp
    src/core/FolderScan.h src/core/FolderScan.cpp
    src/core/ViewMath.h src/core/ViewMath.cpp
    src/core/Project.h src/core/Project.cpp
    src/core/Fingerprint.h src/core/Fingerprint.cpp
    src/core/Translation.h src/core/Translation.cpp
    src/core/Spell.h src/core/Spell.cpp
    src/core/ModelApi.h src/core/ModelApi.cpp
    src/core/Zip.h src/core/Zip.cpp
)
target_include_directories(tbcore PUBLIC src)
target_link_libraries(tbcore PUBLIC Qt6::Core Qt6::Gui Qt6::Sql Qt6::Network Qt6::Concurrent)
# Проверка ошибок без интернета: Hunspell (тот же, что в LibreOffice и Firefox) и русский словарь LibreOffice
# (А. И. Лебедев, лицензия BSD). Версии закреплены; словарь проверяется по SHA-256 и зашивается в программу.
# В Hunspell (лицензия MPL) изменены только пределы времени на варианты — tools/hunspell_patch.cmake.
include(FetchContent)
set(BUILD_SHARED_LIBS_SAVED "${BUILD_SHARED_LIBS}")
set(BUILD_SHARED_LIBS OFF)
FetchContent_Declare(hunspell GIT_REPOSITORY https://github.com/hunspell/hunspell.git GIT_TAG v1.7.6 GIT_SHALLOW TRUE EXCLUDE_FROM_ALL
    PATCH_COMMAND ${CMAKE_COMMAND} -P "${CMAKE_SOURCE_DIR}/tools/hunspell_patch.cmake" UPDATE_DISCONNECTED TRUE)
FetchContent_MakeAvailable(hunspell)
set(BUILD_SHARED_LIBS "${BUILD_SHARED_LIBS_SAVED}")
set_target_properties(hunspell PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(tbcore PRIVATE hunspell)
if(WIN32)
    target_link_libraries(tbcore PRIVATE crypt32)   # ключ сервиса модели — шифрование Windows (DPAPI)
endif()
set(TB_DICT_COMMIT 79195b017e6d70151337856c59e7d13d311d6630)
set(TB_DICT_DIR "${CMAKE_BINARY_DIR}/dict")
foreach(f "ru_RU.aff|38ce7d4af78e211e9bafe4bf7e3d6a2c420591136cb738ec6648f8fdf6524cd7"
          "ru_RU.dic|f6047416a0204adbecf3a451b874ec8a97ee37e2cbc714466ef04d8dbcc0d6fc"
          "README_ru_RU.txt|")
    string(REPLACE "|" ";" f "${f}")
    list(GET f 0 name)
    list(GET f 1 hash)
    if(hash)
        set(check EXPECTED_HASH SHA256=${hash})
    else()
        set(check)
    endif()
    if(NOT EXISTS "${TB_DICT_DIR}/${name}")
        file(DOWNLOAD "https://raw.githubusercontent.com/LibreOffice/dictionaries/${TB_DICT_COMMIT}/ru_RU/${name}"
             "${TB_DICT_DIR}/${name}" ${check} STATUS st TLS_VERIFY ON)
        list(GET st 0 code)
        if(NOT code EQUAL 0)
            file(REMOVE "${TB_DICT_DIR}/${name}")
            message(FATAL_ERROR "Не скачался словарь ${name}: ${st}")
        endif()
    endif()
endforeach()
qt_add_resources(tbcore "tbcore_dict" PREFIX "/dict" BASE "${TB_DICT_DIR}"
    FILES "${TB_DICT_DIR}/ru_RU.aff" "${TB_DICT_DIR}/ru_RU.dic" "${TB_DICT_DIR}/README_ru_RU.txt")
# zlib — распаковка дополнения CUDA (архивы .whl) по частям, без загрузки DLL в память целиком
# (zlib 1.4 из vcpkg приходит со своим описанием для CMake и другими именами файлов — сначала оно)
find_package(ZLIB CONFIG QUIET)
if(TARGET ZLIB::ZLIBSTATIC)
    set(TB_ZLIB ZLIB::ZLIBSTATIC)
elseif(TARGET ZLIB::ZLIB)
    set(TB_ZLIB ZLIB::ZLIB)
else()
    find_path(TB_ZLIB_INC zlib.h)
    find_library(TB_ZLIB_LIB NAMES zs z zlib zlibstatic)
    if(NOT TB_ZLIB_INC OR NOT TB_ZLIB_LIB)
        message(FATAL_ERROR "Не найдена zlib (zlib.h и библиотека)")
    endif()
    add_library(tb_zlib INTERFACE)
    target_include_directories(tb_zlib INTERFACE "${TB_ZLIB_INC}")
    target_link_libraries(tb_zlib INTERFACE "${TB_ZLIB_LIB}")
    set(TB_ZLIB tb_zlib)
endif()
message(STATUS "zlib: ${TB_ZLIB} ${TB_ZLIB_LIB}")
# FreeType (ниже) берёт zlib, если видит ZLIB_FOUND, даже с FT_DISABLE_ZLIB — ему zlib не нужна
unset(ZLIB_FOUND)
unset(ZLIB_FOUND CACHE)
target_link_libraries(tbcore PRIVATE ${TB_ZLIB})

# ---- Программа ----
qt_add_executable(Transbik2 WIN32
    src/main.cpp
    src/platform/WindowChrome.h src/platform/WindowChrome.cpp
)
set_source_files_properties(qml/Theme.qml qml/Icons.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
qt_add_qml_module(Transbik2
    URI Transbik
    VERSION 1.0
    SOURCES
        src/app/App.h src/app/App.cpp
        src/app/RecentModel.h src/app/RecentModel.cpp
        src/app/ThumbProvider.h src/app/ThumbProvider.cpp
        src/app/FolderBrowser.h src/app/FolderBrowser.cpp
        src/app/Chapter.h src/app/Chapter.cpp src/app/ChapterResult.cpp src/app/ChapterBrush.cpp src/app/ChapterQwen.cpp src/app/ChapterOutput.cpp
        src/app/Models.h src/app/Models.cpp src/app/ModelsQwen.cpp
        src/app/PhraseList.h src/app/PhraseList.cpp
        src/app/PageView.h src/app/PageView.cpp
        src/app/PixelSnap.h src/app/PixelSnap.cpp
    QML_FILES
        qml/Main.qml
        qml/Theme.qml
        qml/Icons.qml
        qml/controls/Icon.qml
        qml/controls/Wave.qml
        qml/controls/TSwitch.qml
        qml/controls/TSlider.qml
        qml/controls/TCheck.qml
        qml/controls/TText.qml
        qml/controls/TToolTip.qml
        qml/controls/IconButton.qml
        qml/controls/TButton.qml
        qml/controls/Spinner.qml
        qml/controls/DashedRect.qml
        qml/controls/TitleBar.qml
        qml/controls/StatusBar.qml
        qml/controls/Toast.qml
        qml/controls/TDialog.qml
        qml/controls/TField.qml
        qml/controls/TSelect.qml
        qml/controls/Pill.qml
        qml/controls/PillButton.qml
        qml/controls/StepsBar.qml
        qml/controls/TWindowDialog.qml
        qml/controls/Segmented.qml
        qml/controls/SettingsCard.qml
        qml/controls/SettingsRow.qml
        qml/controls/Note.qml
        qml/controls/LimitNote.qml
        qml/controls/FormatChips.qml
        qml/screens/StartScreen.qml
        qml/screens/ChapterCard.qml
        qml/screens/FolderPicker.qml
        qml/screens/ChapterScreen.qml
        qml/screens/PhraseFrames.qml
        qml/screens/TranslatePanel.qml
        qml/screens/TranslateSide.qml qml/screens/ResultSide.qml qml/screens/ResultFrames.qml qml/screens/MessagesPanel.qml
        qml/screens/TranslateTable.qml
        qml/screens/TranslationField.qml
        qml/screens/SpellMenu.qml
        qml/screens/SpellErrors.qml
        qml/screens/FindReplace.qml
        qml/screens/FindRedoDialog.qml
        qml/screens/ModelsAskDialog.qml
        qml/screens/CudaOfferDialog.qml
        qml/screens/CloseBusyDialog.qml
        qml/screens/RelinkDialog.qml
        qml/screens/SettingsWindow.qml
        qml/screens/SetClean.qml
        qml/screens/SetComfy.qml
        qml/screens/SetOutput.qml
        qml/screens/SetChapter.qml
        qml/screens/BrushPaint.qml
        qml/screens/QwenPiece.qml
        qml/screens/NoComfyDialog.qml
        qml/screens/NewChapterDialog.qml
        qml/screens/ZipAskDialog.qml
        qml/screens/SetSave.qml
        qml/screens/SetView.qml
        qml/screens/SetTranslate.qml
    RESOURCES
        assets/fonts/Inter-Regular.ttf
        assets/fonts/Inter-Medium.ttf
        assets/fonts/Inter-SemiBold.ttf
        assets/fonts/Inter-Bold.ttf
        assets/fonts/Inter-ExtraBold.ttf
)
target_include_directories(Transbik2 PRIVATE src src/app)
target_compile_definitions(Transbik2 PRIVATE TRANSBIK_VERSION="${PROJECT_VERSION}")
if(TRANSBIK_DEV)
    target_compile_definitions(Transbik2 PRIVATE TRANSBIK_DEV)
endif()
target_link_libraries(Transbik2 PRIVATE tbcore tbengine Qt6::Concurrent Qt6::Quick Qt6::QuickControls2 Qt6::QuickShapes)

if(MSVC)
    add_compile_options(/utf-8)
    add_compile_definitions(_USE_MATH_DEFINES)   # M_PI в <cmath>: у Microsoft без этого его нет
    target_compile_options(tbcore PRIVATE /utf-8)
    target_compile_options(Transbik2 PRIVATE /utf-8)
endif()
if(WIN32)
    target_compile_definitions(Transbik2 PRIVATE _WIN32_WINNT=0x0A00 NOMINMAX)
    target_compile_definitions(tbcore PRIVATE _WIN32_WINNT=0x0A00 NOMINMAX)
    target_link_libraries(tbcore PUBLIC dbghelp)
    target_link_libraries(Transbik2 PRIVATE dwmapi user32)
endif()

# ---- Автотесты ----
enable_testing()
# Движок страницы: слои, наложения, сборка готовой картинки
qt_add_library(tbengine STATIC
    src/engine/Blend.h src/engine/Blend.cpp
    src/engine/Layer.h
    src/engine/EffectStyle.h
    src/engine/Compositor.h src/engine/Compositor.cpp
    src/engine/PageDoc.h src/engine/PageDoc.cpp
    src/engine/GpuCompositor.h src/engine/GpuCompositor.cpp
    src/engine/Export.h src/engine/Export.cpp
    src/engine/Release.h src/engine/Release.cpp
    src/engine/Psd.h src/engine/Psd.cpp
    src/engine/Font.h src/engine/Font.cpp
    src/engine/Typeset.h src/engine/Typeset.cpp
    src/engine/Adjust.h src/engine/Adjust.cpp
    src/engine/Filters.h src/engine/Filters.cpp
    src/engine/Transform.h src/engine/Transform.cpp
    src/engine/LayerTransform.h src/engine/LayerTransform.cpp
    src/engine/Watermark.h src/engine/Watermark.cpp
    src/engine/Effects.h src/engine/Effects.cpp
    src/engine/Ml.h src/engine/Ml.cpp
    src/engine/TextFind.h src/engine/TextFind.cpp
    src/engine/CvLike.h src/engine/CvLike.cpp
    src/engine/Clean.h src/engine/Clean.cpp
    src/engine/Analyze.h src/engine/Analyze.cpp
    src/engine/Parse.h src/engine/Parse.cpp
    src/engine/Insert.h src/engine/Insert.cpp
    src/engine/Lama.h src/engine/Lama.cpp
    src/engine/Brush.h src/engine/Brush.cpp
    src/engine/Sam.h src/engine/Sam.cpp
    src/engine/QwenPlan.h src/engine/QwenPlan.cpp
    src/engine/Numbered.h src/engine/Numbered.cpp
)
# Правила переноса русских слов (hyph-ru, LPPL) — внутри движка, чтобы работали и в программе, и в тестах
qt_add_resources(tbengine "tbengine_hyphen" PREFIX "/hyphen" BASE assets/hyphen FILES assets/hyphen/hyph-ru.tex)
target_include_directories(tbengine PUBLIC src)
target_link_libraries(tbengine PUBLIC tbcore Qt6::Core Qt6::Gui Qt6::GuiPrivate Qt6::Concurrent)
# Свои кодировщики готовых файлов: libjpeg-turbo (JPG), libwebp (WebP), libdeflate (сжатие PNG)
# FreeType — ровно той же версии, что в старом Transbik (Pillow 13.0.0 несёт FreeType 2.14.3): от версии зависят
# точки букв (например, две точки над «ё»), а вёрстка и рисование должны совпадать со старой программой.
include(FetchContent)
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS_SAVED "${BUILD_SHARED_LIBS}")
set(BUILD_SHARED_LIBS OFF)
FetchContent_Declare(freetype GIT_REPOSITORY https://github.com/freetype/freetype.git GIT_TAG VER-2-14-3 GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(freetype)
set(BUILD_SHARED_LIBS "${BUILD_SHARED_LIBS_SAVED}")
set_target_properties(freetype PROPERTIES POSITION_INDEPENDENT_CODE ON)
find_package(JPEG REQUIRED)
find_package(WebP CONFIG REQUIRED)
# libdeflate — сжатие PNG: в 2–3 раза быстрее zlib при том же или меньшем весе файла
find_package(libdeflate CONFIG REQUIRED)
if(TARGET libdeflate::libdeflate_static)
    set(TB_DEFLATE libdeflate::libdeflate_static)
else()
    set(TB_DEFLATE libdeflate::libdeflate_shared)
endif()
target_link_libraries(tbengine PRIVATE JPEG::JPEG WebP::webp WebP::libwebpmux ${TB_DEFLATE} freetype)
# ONNX Runtime (Microsoft) — нейросети поиска текста, распознавания и чистки. Папка готовой сборки — TB_ORT_DIR:
# include/ (или build/native/include/ в пакете NuGet) и библиотека. На Windows — сборка с DirectML (любая видеокарта).
set(TB_ORT_DIR "$ENV{TB_ORT_DIR}" CACHE PATH "Папка готовой сборки ONNX Runtime")
find_path(TB_ORT_INCLUDE onnxruntime_cxx_api.h PATHS "${TB_ORT_DIR}/include" "${TB_ORT_DIR}/build/native/include" NO_DEFAULT_PATH REQUIRED)
find_library(TB_ORT_LIB NAMES onnxruntime PATHS "${TB_ORT_DIR}/lib" "${TB_ORT_DIR}/runtimes/win-x64/native" NO_DEFAULT_PATH REQUIRED)
target_include_directories(tbengine PRIVATE "${TB_ORT_INCLUDE}")
target_link_libraries(tbengine PRIVATE "${TB_ORT_LIB}")
# ONNX Runtime подгружается при первом обращении: тогда программа и выбирает сборку (с CUDA из дополнения или обычную)
target_compile_definitions(tbengine PRIVATE ORT_API_MANUAL_INIT)
if(WIN32)
    target_link_options(tbengine INTERFACE "/DELAYLOAD:onnxruntime.dll")
    target_link_libraries(tbengine INTERFACE delayimp)
endif()
if(EXISTS "${TB_ORT_INCLUDE}/dml_provider_factory.h")
    # заголовок DirectML.h — из пакета DirectML (TB_DML_DIR)
    target_compile_definitions(tbengine PRIVATE TB_DIRECTML)
    target_include_directories(tbengine PRIVATE "$ENV{TB_DML_DIR}/include")
endif()
# библиотеки ONNX Runtime (и DirectML) кладутся рядом с программой и тестами
file(GLOB TB_ORT_RUNTIME "${TB_ORT_DIR}/lib/libonnxruntime*.so*" "${TB_ORT_DIR}/runtimes/win-x64/native/*.dll" "$ENV{TB_DML_DIR}/bin/x64-win/DirectML.dll")

# На Windows шейдеры собираются заранее (в готовый код Direct3D): первое открытие главы не ждёт их сборки
if(WIN32)
    set(TB_SHADER_PRECOMPILE PRECOMPILE)
endif()
qt_add_shaders(tbengine "tbengine_shaders"
    PREFIX "/"
    GLSL "330,300es"
    HLSL 50
    MSL 12
    ${TB_SHADER_PRECOMPILE}
    FILES shaders/full.vert shaders/blend.frag shaders/view.vert shaders/view.frag shaders/resample.frag
)
if(MSVC)
    target_compile_options(tbengine PRIVATE /utf-8)
endif()

qt_add_executable(test_engine tests/test_engine.cpp)
target_link_libraries(test_engine PRIVATE tbengine Qt6::Test)
add_test(NAME engine COMMAND test_engine)

qt_add_executable(test_gpu tests/test_gpu.cpp)
target_link_libraries(test_gpu PRIVATE tbengine Qt6::Test)
add_test(NAME gpu COMMAND test_gpu)

qt_add_executable(test_find tests/test_find.cpp)
target_link_libraries(test_find PRIVATE tbengine Qt6::Test)
add_test(NAME find COMMAND test_find)

# Свои узлы ComfyUI — рядом с программой (ComfyUI берёт их из папки программы).
# Узел ComfyUI-GGUF (city96, Apache-2.0) — для «Лёгкой» модели Qwen; закреплённая версия, берётся при сборке.
FetchContent_Declare(comfygguf GIT_REPOSITORY https://github.com/city96/ComfyUI-GGUF.git GIT_TAG 6ea2651e7df66d7585f6ffee804b20e92fb38b8a
    UPDATE_DISCONNECTED TRUE)
FetchContent_GetProperties(comfygguf)
if(NOT comfygguf_POPULATED)
    FetchContent_Populate(comfygguf)
endif()
add_custom_command(TARGET Transbik2 POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/comfy_nodes" "$<TARGET_FILE_DIR:Transbik2>/comfy_nodes"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:Transbik2>/comfy_nodes/ComfyUI-GGUF"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${comfygguf_SOURCE_DIR}/__init__.py" "${comfygguf_SOURCE_DIR}/dequant.py"
            "${comfygguf_SOURCE_DIR}/loader.py" "${comfygguf_SOURCE_DIR}/nodes.py" "${comfygguf_SOURCE_DIR}/ops.py" "${comfygguf_SOURCE_DIR}/LICENSE"
            "${comfygguf_SOURCE_DIR}/requirements.txt" "$<TARGET_FILE_DIR:Transbik2>/comfy_nodes/ComfyUI-GGUF")
foreach(t Transbik2 test_engine test_gpu test_find)
    foreach(f ${TB_ORT_RUNTIME})
        add_custom_command(TARGET ${t} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different "${f}" "$<TARGET_FILE_DIR:${t}>")
    endforeach()
endforeach()
if(NOT WIN32)
    set_target_properties(Transbik2 test_engine test_gpu test_find PROPERTIES BUILD_RPATH "$ORIGIN")
endif()

qt_add_executable(test_core tests/test_core.cpp)
target_link_libraries(test_core PRIVATE tbcore Qt6::Test)
add_test(NAME core COMMAND test_core)
