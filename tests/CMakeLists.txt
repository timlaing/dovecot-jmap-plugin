add_executable(test_module_abi test_module_abi.c)
target_compile_features(test_module_abi PRIVATE c_std_99)
if (CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_module_abi PRIVATE -Wall -Wextra -Werror)
endif ()
target_link_libraries(test_module_abi PRIVATE "${CMAKE_DL_LIBS}")
add_test(NAME module-abi COMMAND test_module_abi $<TARGET_FILE:${JMAP_MODULE}>)

add_executable(test_settings test_settings.c)
target_link_libraries(test_settings PRIVATE jmap-settings-lib "${LIBDOVECOT}")
add_test(NAME settings-defaults-and-bounds COMMAND test_settings)

add_executable(test_settings_abi test_settings_abi.c)
target_include_directories(test_settings_abi PRIVATE "${DOVECOT_INCLUDE_DIR}")
target_link_libraries(test_settings_abi PRIVATE "${CMAKE_DL_LIBS}")
add_test(NAME settings-module-abi
    COMMAND test_settings_abi $<TARGET_FILE:${JMAP_SETTINGS_MODULE}>)

add_executable(test_http test_http.c)
target_link_libraries(test_http PRIVATE jmap-core "${LIBDOVECOT}")
add_test(NAME http-parsing-and-problems COMMAND test_http)

add_executable(test_auth test_auth.c)
target_link_libraries(test_auth PRIVATE jmap-core "${LIBDOVECOT}")
add_test(NAME auth-decoding-and-identity COMMAND test_auth)

add_executable(test_core_engine test_core_engine.c)
target_link_libraries(test_core_engine PRIVATE jmap-core "${LIBDOVECOT}")
add_test(NAME rfc8620-core-engine COMMAND test_core_engine)

add_executable(test_session test_session.c)
target_link_libraries(test_session PRIVATE jmap-core "${LIBDOVECOT}")
add_test(NAME rfc8620-session COMMAND test_session)

add_executable(test_mailbox test_mailbox.c)
target_link_libraries(test_mailbox PRIVATE jmap-core "${LIBDOVECOT_STORAGE}" "${LIBDOVECOT}")
add_test(NAME mailbox-model COMMAND test_mailbox)

add_executable(test_email test_email.c)
target_link_libraries(test_email PRIVATE jmap-core "${LIBDOVECOT_STORAGE}" "${LIBDOVECOT}")
add_test(NAME email-model COMMAND test_email)

add_executable(test_state test_state.c)
target_link_libraries(test_state PRIVATE jmap-core "${LIBDOVECOT_STORAGE}" "${LIBDOVECOT}")
add_test(NAME state-and-changes COMMAND test_state)

add_executable(test_filter test_filter.c)
target_link_libraries(test_filter PRIVATE jmap-core "${LIBDOVECOT_STORAGE}" "${LIBDOVECOT}")
add_test(NAME filter-ast COMMAND test_filter)

add_executable(test_abuse test_abuse.c)
target_link_libraries(test_abuse PRIVATE jmap-core "${LIBDOVECOT_STORAGE}" "${LIBDOVECOT}")
add_test(NAME abuse-input-corpus COMMAND test_abuse)

add_executable(test_json_request test_json_request.c)
target_link_libraries(test_json_request PRIVATE jmap-core "${LIBDOVECOT}")
add_test(NAME json-limits-and-request-validation COMMAND test_json_request)

add_executable(test_coverage_extra test_coverage_extra.c)
target_link_libraries(test_coverage_extra PRIVATE jmap-core "${LIBDOVECOT_STORAGE}" "${LIBDOVECOT}")
add_test(NAME coverage-extra COMMAND test_coverage_extra)
