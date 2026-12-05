cmake_minimum_required(VERSION 3.24) # Современные presets, FindVulkan и флаг cmake --fresh.
project(lab4-shadows LANGUAGES C CXX) # ЛР4: ИМЯ ИСПОЛНЯЕМОГО ФАЙЛА С ТЕНЯМИ.

find_package(Vulkan 1.4.321 REQUIRED) # Заголовки SDK и vulkan-1.lib; сам GPU может поддерживать более ранний API.
find_program(GLSLC NAMES glslc HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin" REQUIRED) # GLSL → SPIR-V.

set(GLFW_LIBRARY_TYPE STATIC) # GLFW встраивается в exe; отдельная DLL не нужна.
set(GLFW_BUILD_EXAMPLES OFF) # В архиве оставлена библиотека, без чужих примеров.
set(GLFW_BUILD_TESTS OFF) # Не собираем тесты GLFW.
set(GLFW_BUILD_DOCS OFF) # Не требуем генератор документации.
set(GLFW_INSTALL OFF) # Всё нужное лежит в самом проекте.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux") # Под Linux используем X11 (XWayland тоже подходит).
    set(GLFW_BUILD_WAYLAND OFF CACHE BOOL "Build the GLFW Wayland backend") # Не нужны wayland-scanner и протоколы.
endif() # На Windows GLFW сам выберет Win32.
add_subdirectory(vendor/glfw) # Исходники входят в архив; загрузок из сети нет.
set(VK_BOOTSTRAP_TEST OFF) # Используем только саму библиотеку.
set(VK_BOOTSTRAP_INSTALL OFF) # Системная установка не требуется.
add_subdirectory(vendor/vk-bootstrap) # Та же библиотека и версия, что в стартовом проекте.

add_executable(${PROJECT_NAME} # Обычное консольное приложение Windows, видно ошибки и вывод Vulkan.
    source/main.cpp # Создание окна, цикл, вызовы приложения.
    source/graphics_internal.cpp # Подготовка Vulkan, экран и наложение ImGui.
    source/application.cpp # Сцена и ссылки на ресурсы.
    source/gpu.cpp # Буферы, изображения и staging.
    source/pixels.cpp # PNG → массив RGBA.
    source/shadow.cpp # ЛР4: КОМПИЛИРУЕМ КОД КАРТЫ ГЛУБИНЫ.
    vendor/imgui/imgui.cpp # Ядро интерфейса.
    vendor/imgui/imgui_draw.cpp # Команды рисования интерфейса.
    vendor/imgui/imgui_tables.cpp # Таблицы (часть библиотеки).
    vendor/imgui/imgui_widgets.cpp # Виджеты: кнопки, списки и ползунки.
    vendor/imgui/backends/imgui_impl_glfw.cpp # События окна и координаты курсора.
    vendor/imgui/backends/imgui_impl_vulkan.cpp # Выполнить команды рисования ImGui в Vulkan.
)
set_source_files_properties(vendor/imgui/backends/imgui_impl_glfw.cpp PROPERTIES COMPILE_DEFINITIONS GLFW_INCLUDE_NONE) # ImGui использует GLFW без заголовков OpenGL.
target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_20) # В C++ коде есть инициализация полей через .имя.
target_include_directories(${PROJECT_NAME} PRIVATE vendor/imgui vendor/vma/include) # Где найти imgui.h и vk_mem_alloc.h.
target_link_libraries(${PROJECT_NAME} PRIVATE glfw vk-bootstrap::vk-bootstrap Vulkan::Vulkan) # Из этих библиотек берутся вызовы GLFW и Vulkan.

if(WIN32) # Целевая система — Windows с Visual Studio.
    if(NOT MSVC) # Загрузка PNG использует WRL из Windows SDK.
        message(FATAL_ERROR "On Windows, use the x64 Visual Studio developer command prompt (MSVC).") # Подсказываем, какой компилятор нужен.
    endif() # Конец проверки компилятора.
    target_compile_options(${PROJECT_NAME} PRIVATE /utf-8 /W3) # Сохраняем UTF-8 комментарии, включаем обычные предупреждения MSVC.
    target_link_libraries(${PROJECT_NAME} PRIVATE windowscodecs ole32 uuid) # WIC декодирует PNG, COM создаёт декодер.
else() # На Linux у WIC нет аналога по интерфейсу, вместо него используем libpng.
    find_package(PNG REQUIRED) # Нужны заголовки и библиотека libpng.
    target_link_libraries(${PROJECT_NAME} PRIVATE PNG::PNG) # Системный декодер PNG для сборки на Linux.
endif() # Платформенный код уже находится в pixels.cpp.

set(shader_dir "${CMAKE_CURRENT_SOURCE_DIR}/shaders") # .vert, .frag и полученные .spv лежат рядом.
set(shader_sources lighting.vert lighting.frag shadow.vert) # ЛР4: ДОБАВЛЯЕМ ВЕРШИННЫЙ ШЕЙДЕР ТЕНИ.
foreach(shader IN LISTS shader_sources) # Для каждого исходника создаём отдельное правило.
    set(output "${shader_dir}/${shader}.spv") # Точный файл, который откроет приложение.
    add_custom_command( # Срабатывает при изменении исходника или общего объявления UBO.
        OUTPUT "${output}" # Файл, который получаем.
        COMMAND "${GLSLC}" "--target-env=vulkan1.3" "-I${shader_dir}" "${shader_dir}/${shader}" -o "${output}" # ЛР4: КОМПИЛИРУЕМ ШЕЙДЕРЫ ДЛЯ VULKAN 1.3.
        DEPENDS "${shader_dir}/${shader}" "${shader_dir}/uniforms.glsl" # При изменении размера UBO перекомпилируются все шейдеры.
        VERBATIM # CMake правильно обработает пробелы в пути.
        COMMENT "Compiling ${shader}" # Строка прогресса в консоли.
    )
    list(APPEND shader_outputs "${output}") # Собираем все будущие .spv в список.
endforeach() # Готовы правила всех шейдеров.
add_custom_target(shaders DEPENDS ${shader_outputs}) # Доступна отдельная команда сборки шейдеров.
add_dependencies(${PROJECT_NAME} shaders) # Обычная сборка exe автоматически вызывает glslc.
