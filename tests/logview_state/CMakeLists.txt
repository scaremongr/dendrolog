find_package(Qt6 REQUIRED COMPONENTS Test)
dendrolog_add_test(logview_state LIBRARIES dendrolog_widgets Qt6::Test TIMEOUT 900 COST 37)
