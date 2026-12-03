find_package(Qt6 REQUIRED COMPONENTS Test)
# dendrolog_app — окно «Find a Schema» (F-17, шаг 5) живёт в оболочке.
dendrolog_add_test(theme_mode LIBRARIES dendrolog_app Qt6::Test TIMEOUT 120 COST 28)
# Иконки панелей перекрашиваются под тему — тесту нужны настоящие ресурсы.
target_sources(theme_mode PRIVATE ${PROJECT_SOURCE_DIR}/resources/resources.qrc)
