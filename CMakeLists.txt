cmake_minimum_required(VERSION 3.19 FATAL_ERROR)

set(JMAP_VERSION "0.0.0" CACHE STRING "Version used for release packages")
project(dovecot-jmap-plugin VERSION ${JMAP_VERSION} LANGUAGES C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(JMAP_WERROR "Treat compiler warnings as errors" ON)
option(JMAP_GCOV_CHILD "Flush gcov counters from forked request children" OFF)

find_path(DOVECOT_INCLUDE_DIR NAMES lib.h PATH_SUFFIXES dovecot REQUIRED)
# Dovecot's public headers require its generated config.h to be included first.
add_compile_definitions(HAVE_CONFIG_H)
include_directories("${DOVECOT_INCLUDE_DIR}")
find_library(LIBDOVECOT NAMES dovecot PATH_SUFFIXES dovecot REQUIRED)
if (NOT EXISTS "${DOVECOT_INCLUDE_DIR}/config.h")
    message(FATAL_ERROR "Dovecot config.h was not found in ${DOVECOT_INCLUDE_DIR}")
endif ()

# Dovecot 2.4 loads modules named lib25_<plugin>_plugin.so and discovers
# settings modules in /usr/lib/dovecot/modules/settings.
set(JMAP_MODULE "lib25_jmap_plugin")
set(JMAP_SETTINGS_MODULE "lib25_jmap_settings")

find_library(LIBDOVECOT_STORAGE NAMES dovecot-storage PATH_SUFFIXES dovecot REQUIRED)

add_library(jmap-settings-lib STATIC src/jmap-settings.c)
target_include_directories(jmap-settings-lib PUBLIC
    "${DOVECOT_INCLUDE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(jmap-settings-lib PUBLIC "${LIBDOVECOT}")

add_library(${JMAP_MODULE} MODULE src/jmap-plugin.c)
target_include_directories(${JMAP_MODULE} PRIVATE "${DOVECOT_INCLUDE_DIR}")
target_link_libraries(${JMAP_MODULE} PRIVATE "${LIBDOVECOT}")
if (CMAKE_C_COMPILER_ID STREQUAL "GNU")
    # Declare the Dovecot runtime dependency even while the plugin calls no
    # external Dovecot symbols yet.
    target_link_options(${JMAP_MODULE} PRIVATE -Wl,--no-as-needed)
endif ()
set_target_properties(${JMAP_MODULE} PROPERTIES
    PREFIX ""
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

add_library(${JMAP_SETTINGS_MODULE} MODULE src/jmap-settings-plugin.c)
target_include_directories(${JMAP_SETTINGS_MODULE} PRIVATE "${DOVECOT_INCLUDE_DIR}")
target_link_libraries(${JMAP_SETTINGS_MODULE} PRIVATE jmap-settings-lib "${LIBDOVECOT}")
set_target_properties(${JMAP_SETTINGS_MODULE} PROPERTIES
    PREFIX ""
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

add_library(jmap-core STATIC
    src/jmap-http.c
    src/jmap-auth.c
    src/jmap-json.c
    src/jmap-errors.c
    src/jmap-request.c
    src/jmap-dispatch.c
    src/jmap-session.c
    src/jmap-routes.c
    src/jmap-mailbox.c
    src/jmap-email.c
    src/jmap-mime.c
    src/jmap-blob.c
    src/jmap-state.c
    src/jmap-read-methods.c
    src/jmap-write-methods.c
    src/jmap-submission.c
    src/jmap-filter.c)
target_include_directories(jmap-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(jmap-core PUBLIC jmap-settings-lib
    "${LIBDOVECOT}" "${LIBDOVECOT_STORAGE}")

add_executable(dovecot-jmap-http src/jmap-worker.c)
target_link_libraries(dovecot-jmap-http PRIVATE
    jmap-core "${LIBDOVECOT}" "${LIBDOVECOT_STORAGE}")
if (JMAP_GCOV_CHILD)
    target_compile_definitions(dovecot-jmap-http PRIVATE JMAP_GCOV_CHILD)
endif ()
set_target_properties(dovecot-jmap-http PROPERTIES
    INSTALL_RPATH "/usr/lib/dovecot")

if (JMAP_WERROR AND (CMAKE_C_COMPILER_ID MATCHES "GNU|Clang"))
    target_compile_options(${JMAP_MODULE} PRIVATE -Wall -Wextra -Werror)
    target_compile_options(${JMAP_SETTINGS_MODULE} PRIVATE -Wall -Wextra -Werror)
    target_compile_options(jmap-settings-lib PRIVATE -Wall -Wextra -Werror)
    target_compile_options(jmap-core PRIVATE -Wall -Wextra -Werror)
    target_compile_options(dovecot-jmap-http PRIVATE -Wall -Wextra -Werror)
endif ()

install(TARGETS ${JMAP_MODULE} DESTINATION /usr/lib/dovecot/modules)
install(TARGETS ${JMAP_SETTINGS_MODULE} DESTINATION /usr/lib/dovecot/modules/settings)
install(TARGETS dovecot-jmap-http DESTINATION /usr/lib/dovecot)
install(FILES packaging/lintian-overrides
    DESTINATION /usr/share/lintian/overrides RENAME dovecot-jmap-plugin)
install(FILES jmap.conf DESTINATION /etc/dovecot/conf.d RENAME 95-jmap.conf)
install(FILES packaging/90-jmap-package-defaults.conf
    DESTINATION /usr/share/dovecot-jmap-plugin)
install(FILES packaging/dovecot-jmap-http.service DESTINATION /usr/lib/systemd/system)
install(FILES packaging/tmpfiles.d/dovecot-jmap.conf DESTINATION /usr/lib/tmpfiles.d)
# Fail-closed reverse-proxy snippets: shipped in available/snippets directories
# only; never enabled globally or included in active vhosts/server blocks.
install(FILES packaging/apache-dovecot-jmap-proxy.conf
    DESTINATION /etc/apache2/conf-available RENAME dovecot-jmap-proxy.conf)
install(FILES packaging/nginx-dovecot-jmap-proxy.conf
    DESTINATION /etc/nginx/snippets RENAME dovecot-jmap-proxy.conf)
install(FILES LICENSE DESTINATION /usr/share/doc/dovecot-jmap-plugin RENAME copyright)

find_program(GZIP_EXECUTABLE gzip)
string(TIMESTAMP DEBIAN_CHANGELOG_DATE "%a, %d %b %Y %H:%M:%S +0000" UTC)
configure_file(packaging/changelog.in changelog.Debian @ONLY)
if (GZIP_EXECUTABLE)
    execute_process(
        COMMAND "${GZIP_EXECUTABLE}" -9 -n -c "${CMAKE_CURRENT_BINARY_DIR}/changelog.Debian"
        OUTPUT_FILE "${CMAKE_CURRENT_BINARY_DIR}/changelog.Debian.gz"
        RESULT_VARIABLE GZIP_RESULT)
    if (NOT GZIP_RESULT EQUAL 0)
        message(FATAL_ERROR "Failed to compress the Debian changelog")
    endif ()
    execute_process(
        COMMAND "${GZIP_EXECUTABLE}" -9 -n -c "${CMAKE_CURRENT_SOURCE_DIR}/CHANGELOG.md"
        OUTPUT_FILE "${CMAKE_CURRENT_BINARY_DIR}/changelog.gz"
        RESULT_VARIABLE GZIP_RESULT)
    if (NOT GZIP_RESULT EQUAL 0)
        message(FATAL_ERROR "Failed to compress the upstream changelog")
    endif ()
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/changelog.Debian.gz"
            DESTINATION /usr/share/doc/dovecot-jmap-plugin)
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/changelog.gz"
            DESTINATION /usr/share/doc/dovecot-jmap-plugin)
else ()
    message(FATAL_ERROR "gzip is required to build Debian changelogs")
endif ()

set(CPACK_GENERATOR "DEB")
set(CPACK_PACKAGE_NAME "dovecot-jmap-plugin")
set(CPACK_PACKAGE_VENDOR "dovecot-jmap-plugin contributors")
set(CPACK_PACKAGE_CONTACT "Tim Laing <11019084+timlaing@users.noreply.github.com>")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "JMAP plugin for Dovecot 2.4")
set(CPACK_DEBIAN_PACKAGE_DESCRIPTION
    "JMAP (RFC 8620/8621) plugin and HTTP worker for Dovecot 2.4.
Provides session, mailbox, email, thread, blob, filter and submission
endpoints using Dovecot authentication and file-backed state.
JMAP is enabled on install on loopback 127.0.0.1:8080 via a package-managed
drop-in with the dovecot-jmap-http.service systemd unit enabled; remote access
requires explicit TLS reverse-proxy configuration. Ships fail-closed
Apache/nginx proxy snippets; neither web server is installed or enabled.")

set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/timlaing/dovecot-jmap-plugin")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_DEBIAN_PACKAGE_VERSION "${PROJECT_VERSION}-1")
set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
set(CPACK_SET_DESTDIR ON)
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
if (NOT CPACK_DEBIAN_PACKAGE_ARCHITECTURE)
    execute_process(
        COMMAND dpkg --print-architecture
        OUTPUT_VARIABLE CPACK_DEBIAN_PACKAGE_ARCHITECTURE
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET)
endif ()
set(CPACK_DEBIAN_PACKAGE_DEPENDS "dovecot-core (>= 2.4.2), libc6")
# Reverse-proxy TLS termination is required for non-loopback listeners, but
# the admin chooses and configures Apache or nginx; neither is installed or
# enabled by this package.
set(CPACK_DEBIAN_PACKAGE_SUGGESTS "apache2, nginx")
set(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
set(CPACK_DEBIAN_PACKAGE_SECTION "mail")
set(CPACK_STRIP_FILES TRUE)
# Normalise control-file permissions: git does not record 0644 vs 0664, and
# lintian rejects a non-0644 conffiles entry regardless of checkout umask.
configure_file(packaging/conffiles "${CMAKE_CURRENT_BINARY_DIR}/conffiles" COPYONLY)
file(CHMOD "${CMAKE_CURRENT_BINARY_DIR}/conffiles"
    PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ)
foreach(MAINT_SCRIPT postinst prerm postrm)
    configure_file("packaging/${MAINT_SCRIPT}"
        "${CMAKE_CURRENT_BINARY_DIR}/${MAINT_SCRIPT}" COPYONLY)
    file(CHMOD "${CMAKE_CURRENT_BINARY_DIR}/${MAINT_SCRIPT}"
        PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE
                    GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
    list(APPEND JMAP_CONTROL_EXTRA "${CMAKE_CURRENT_BINARY_DIR}/${MAINT_SCRIPT}")
endforeach()
set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA
    "${CMAKE_CURRENT_BINARY_DIR}/conffiles" ${JMAP_CONTROL_EXTRA})

include(CPack)

include(CTest)
if (BUILD_TESTING)
    add_executable(smtp-sink tests/fixtures/smtp-sink.c)
    add_subdirectory(tests)
endif ()
