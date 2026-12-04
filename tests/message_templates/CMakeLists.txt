find_package(Qt6 REQUIRED COMPONENTS Test)
dendrolog_add_test(message_templates LIBRARIES dendrolog_widgets Qt6::Test TIMEOUT 300)
