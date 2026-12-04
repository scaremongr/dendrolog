# Тесты без дисплея (offscreen). Каждый каталог — один исполняемый файл из
# своего main.cpp, слинкованный с библиотеками приложения (dendrolog_core /
# dendrolog_widgets / dendrolog_app — у окна целиком, mainwindow_smoke);
# исходники приложения тесты сами не компилируют. Ресурсы (иконки, справка)
# тест, которому они нужны, добавляет себе сам: resources/resources.qrc.

# На Windows тестовому exe нужны Qt DLL — каталог Qt bin идёт в PATH теста.
if(WIN32)
    get_target_property(_qt_core_loc Qt6::Core LOCATION)
    get_filename_component(DENDROLOG_QT_BIN_DIR "${_qt_core_loc}" DIRECTORY)
endif()

# Прогон под санитайзером (DENDROLOG_SANITIZER в корневом CMakeLists.txt):
# опции рантайма и файлы подавлений — через окружение теста, таймауты
# умножаются. Qt не инструментирован, поэтому TSan замедляет тесты в разы
# сильнее, чем ASan.
set(DENDROLOG_SANITIZER_ENV "")
set(DENDROLOG_TEST_TIMEOUT_FACTOR 1)
set(_supp_dir "${CMAKE_CURRENT_SOURCE_DIR}/sanitizers")
if(DENDROLOG_SANITIZER STREQUAL "address")
    set(DENDROLOG_TEST_TIMEOUT_FACTOR 4)
    set(DENDROLOG_SANITIZER_ENV
        "ASAN_OPTIONS=detect_leaks=1:detect_stack_use_after_return=1:strict_string_checks=1:check_initialization_order=1"
        "LSAN_OPTIONS=suppressions=${_supp_dir}/lsan.supp:print_suppressions=0"
        # Сборка оставляет UBSan «восстановимым», иначе рантайм не смотрит в
        # подавления; падать на первой находке велит halt_on_error.
        "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1:suppressions=${_supp_dir}/ubsan.supp")
elseif(DENDROLOG_SANITIZER STREQUAL "thread")
    set(DENDROLOG_TEST_TIMEOUT_FACTOR 10)
    set(DENDROLOG_SANITIZER_ENV
        "TSAN_OPTIONS=suppressions=${_supp_dir}/tsan.supp:print_suppressions=0:second_deadlock_stack=1")
endif()

# Варианты тестов без шрифтов (P-11). Ширина знака на раннере Windows другая,
# чем на Linux, и проверка картинки, зависящая от неё, падала только в
# `build / windows` (U-49). Без шрифтов (fontconfig с пустым каталогом) Qt
# рисует знаки квадратами шириной в кегль — шире любого настоящего шрифта, и
# такой прогон повторил провал Windows один в один. Тест из списка ниже
# получает второй тест <имя>_nofonts: тот же код, своя копия exe в
# <каталог теста>/nofonts/ (свой каталог настроек — маркер portable рядом —
# поэтому оба идут параллельно и не делят ini, схемы и память файлов) и
# FONTCONFIG_FILE на развёрнутый шаблон tests/common/nofonts.conf.in.
# Только Linux и только обычная сборка: fontconfig есть лишь там, а под
# санитайзерами вариант удвоил бы самые долгие тесты набора.
# Список — тесты с картинками и геометрией текста; mainwindow_smoke (~90 с)
# не в нём: полный ctest -j4 вырос бы больше чем на 40 с.
set(DENDROLOG_NOFONTS_TESTS
    theme_mode row_chrome schema_edit logview_state filter_summary
    level_counts time_delta message_templates)
set(DENDROLOG_NOFONTS OFF)
if(UNIX AND NOT APPLE AND NOT DENDROLOG_SANITIZER)
    set(DENDROLOG_NOFONTS ON)
    set(DENDROLOG_NOFONTS_DIR "${CMAKE_CURRENT_BINARY_DIR}/nofonts")
    file(MAKE_DIRECTORY "${DENDROLOG_NOFONTS_DIR}/empty" "${DENDROLOG_NOFONTS_DIR}/cache")
    configure_file("${PROJECT_SOURCE_DIR}/tests/common/nofonts.conf.in"
        "${DENDROLOG_NOFONTS_DIR}/fonts.conf" @ONLY)
endif()

# dendrolog_add_test(<имя теста> LIBRARIES <цели>...
#                    [TARGET <имя exe>] [TIMEOUT <секунды>] [COST <секунды>])
# Исходник — main.cpp в каталоге, откуда вызвана функция; имя exe по
# умолчанию совпадает с именем теста.
#
# Набор идёт параллельно (ctest -j, P-10). Тест обязан это выдерживать:
#   • временные файлы — только QTemporaryDir / QTemporaryFile (или имя с PID);
#     в каталог исходников и в testdata/ не писать;
#   • каталог настроек — каталог exe (маркер portable ниже), свой у теста;
#   • ждать состояние (testdocs::waitFor / settle), а не время: под
#     параллельной нагрузкой и санитайзером таймер ничего не гарантирует.
# Каждый тест занимает около одного ядра (замер P-10), поэтому PROCESSORS
# не задан. COST — примерная длительность в Release: CTest начинает с самых
# долгих, и прогон не ждёт хвостом тест, стартовавший последним (на свежем
# CI данных о прошлых прогонах нет).
function(dendrolog_add_test test_name)
    cmake_parse_arguments(ARG "" "TARGET;TIMEOUT;COST" "LIBRARIES" ${ARGN})
    if(NOT ARG_TARGET)
        set(ARG_TARGET ${test_name})
    endif()

    add_executable(${ARG_TARGET} main.cpp)
    target_include_directories(${ARG_TARGET} PRIVATE ${PROJECT_SOURCE_DIR}/tests/common)
    target_link_libraries(${ARG_TARGET} PRIVATE ${ARG_LIBRARIES})

    # Каталог настроек теста — каталог его exe: маркер portable включает
    # portable-режим AppSettings::configDir(). У каждого теста и каждого
    # каталога сборки (build, build-asan, build-tsan) он свой, поэтому
    # параллельные прогоны не делят ini, схемы и память файлов, а настоящий
    # каталог настроек пользователя тесты не трогают (P-10).
    # Маркер ставится и при конфигурации (exe, собранный до появления этого
    # правила, может не перелинковаться), и после сборки — на случай другого
    # каталога вывода.
    if(CMAKE_CONFIGURATION_TYPES)
        foreach(_config IN LISTS CMAKE_CONFIGURATION_TYPES)
            file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/${_config}")
            file(TOUCH "${CMAKE_CURRENT_BINARY_DIR}/${_config}/portable")
        endforeach()
    else()
        file(TOUCH "${CMAKE_CURRENT_BINARY_DIR}/portable")
    endif()
    add_custom_command(TARGET ${ARG_TARGET} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E touch "$<TARGET_FILE_DIR:${ARG_TARGET}>/portable"
        VERBATIM)

    add_test(NAME ${test_name} COMMAND ${ARG_TARGET})
    if(ARG_TIMEOUT)
        math(EXPR _timeout "${ARG_TIMEOUT} * ${DENDROLOG_TEST_TIMEOUT_FACTOR}")
        set_tests_properties(${test_name} PROPERTIES TIMEOUT ${_timeout})
    endif()
    if(ARG_COST)
        set_tests_properties(${test_name} PROPERTIES COST ${ARG_COST})
    endif()
    if(DENDROLOG_SANITIZER_ENV)
        set_tests_properties(${test_name} PROPERTIES
            ENVIRONMENT "${DENDROLOG_SANITIZER_ENV}")
    endif()
    if(WIN32)
        set_tests_properties(${test_name} PROPERTIES
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${DENDROLOG_QT_BIN_DIR}")
    endif()

    if(DENDROLOG_NOFONTS AND test_name IN_LIST DENDROLOG_NOFONTS_TESTS)
        set(_nofonts_name ${test_name}_nofonts)
        set(_nofonts_dir "${CMAKE_CURRENT_BINARY_DIR}/nofonts")
        file(MAKE_DIRECTORY "${_nofonts_dir}")
        file(TOUCH "${_nofonts_dir}/portable")
        add_custom_command(TARGET ${ARG_TARGET} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "${_nofonts_dir}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:${ARG_TARGET}>" "${_nofonts_dir}/"
            COMMAND ${CMAKE_COMMAND} -E touch "${_nofonts_dir}/portable"
            VERBATIM)
        add_test(NAME ${_nofonts_name}
            COMMAND "${_nofonts_dir}/$<TARGET_FILE_NAME:${ARG_TARGET}>")
        set_tests_properties(${_nofonts_name} PROPERTIES
            ENVIRONMENT "FONTCONFIG_FILE=${DENDROLOG_NOFONTS_DIR}/fonts.conf"
            LABELS nofonts)
        if(ARG_TIMEOUT)
            set_tests_properties(${_nofonts_name} PROPERTIES TIMEOUT ${_timeout})
        endif()
        if(ARG_COST)
            set_tests_properties(${_nofonts_name} PROPERTIES COST ${ARG_COST})
        endif()
    endif()
endfunction()

add_subdirectory(keyed_schema)
add_subdirectory(lineindex_smoke)
add_subdirectory(dirscanner_smoke)
add_subdirectory(logstore_equivalence)
add_subdirectory(logview_state)
add_subdirectory(viewexport)
add_subdirectory(search_results)
add_subdirectory(field_source)
add_subdirectory(field_schema)
add_subdirectory(quick_search)
add_subdirectory(quick_search_field)
add_subdirectory(logview_lifecycle)
add_subdirectory(goto_location)
add_subdirectory(level_jump)
add_subdirectory(bookmarks)
add_subdirectory(nav_history)
add_subdirectory(theme_mode)
add_subdirectory(builtin_schemas)
add_subdirectory(open_routing)
add_subdirectory(schema_store)
add_subdirectory(schema_edit)
add_subdirectory(schema_fit)
add_subdirectory(line_template)
add_subdirectory(schema_inference)
add_subdirectory(schema_proposal)
add_subdirectory(ai_schema_client)
add_subdirectory(textencoding)
add_subdirectory(ansi_escape)
add_subdirectory(record_identity)
add_subdirectory(scrollbar_marks)
add_subdirectory(encoding_ui)
add_subdirectory(document_state)
add_subdirectory(user_regex)
add_subdirectory(unpack)
add_subdirectory(row_chrome)
add_subdirectory(compressed_tabs)
add_subdirectory(command_output)
add_subdirectory(time_delta)
add_subdirectory(filter_summary)
add_subdirectory(level_counts)
add_subdirectory(message_templates)
add_subdirectory(field_values)
add_subdirectory(baseline_dump)
add_subdirectory(mainwindow_smoke)

# Проверка самой проверки: слой tests/sanitizers/tsan_qt_sync.cpp не должен ни
# пропускать правильные передачи через Qt как гонки, ни прятать настоящие.
if(DENDROLOG_SANITIZER STREQUAL "thread")
    add_subdirectory(tsan_canary)
endif()
