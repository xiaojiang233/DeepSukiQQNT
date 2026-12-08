# DeepSuki QQNT protocol runtime and OneBot server.
# Third-party dependencies only; must never include product/ or private/ headers.

find_package(OpenSSL REQUIRED)
find_package(Trantor CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(ZLIB REQUIRED)
find_package(c-ares CONFIG REQUIRED)

option(DEEPSUKI_QQNT_BUILD_TESTS "Build qqnt unit tests" ${DEEPSUKI_BUILD_TESTS})
option(DEEPSUKI_QQNT_BUILD_TOOLS "Build qqnt command line tools" ON)

add_library(deepsuki_qqnt STATIC
    src/crypto/hash.cpp
    src/crypto/tea.cpp
    src/crypto/secp192k1.cpp
    src/codec/wire.cpp
    src/codec/tlv.cpp
    src/codec/mini_proto.cpp
    src/codec/service_frame.cpp
    src/codec/sso.cpp
    src/net/http_ws_util.cpp
    src/net/async_http.cpp
    src/net/backup_dns.cpp
    src/net/resource_loader.cpp
    src/highway/frame.cpp
    src/highway/uploader.cpp
    src/wtlogin/trans_emp.cpp
    src/wtlogin/login_reply.cpp
    src/wtlogin/nt_login.cpp
    src/platform/profile.cpp
    src/sign/whitelist.cpp
    src/sign/qsign_client.cpp
    src/msf/msf_client.cpp
    src/msf/sso_transport.cpp
    src/session/credential_store.cpp
    src/session/session_store.cpp
    src/session/keystore_file.cpp
    src/session/ticket_import.cpp
    src/session/qr_login_flow.cpp
    src/session/bot_session.cpp
    src/protocol/system_services.cpp
    src/protocol/contact_services.cpp
    src/protocol/group_operations.cpp
    src/protocol/social_ops.cpp
    src/protocol/message_codec.cpp
    src/protocol/rich_media.cpp
    src/protocol/group_fs.cpp
    src/protocol/long_msg.cpp
    src/protocol/qzone.cpp
    src/management/config.cpp
    src/logging/console_logger.cpp
    src/runtime/bot_client.cpp
    src/runtime/media_pipeline.cpp
    src/onebot11/cq_codec.cpp
    src/onebot11/config.cpp
    src/onebot11/server.cpp
    src/milky/server.cpp
    src/native/qqnt_api.cpp
    src/util/qr_code.cpp
)
add_library(DeepSuki::QQNT ALIAS deepsuki_qqnt)

target_compile_features(deepsuki_qqnt PUBLIC cxx_std_23)
target_include_directories(deepsuki_qqnt PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_link_libraries(deepsuki_qqnt PUBLIC
    OpenSSL::SSL
    OpenSSL::Crypto
    c-ares::cares
    Trantor::Trantor
    nlohmann_json::nlohmann_json
    ZLIB::ZLIB
)

if(WIN32)
    target_link_libraries(deepsuki_qqnt PUBLIC ws2_32)
    target_compile_definitions(deepsuki_qqnt PUBLIC
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _WIN32_WINNT=0x0A00
    )
endif()
if(COMMAND deepsuki_apply_warnings)
    deepsuki_apply_warnings(deepsuki_qqnt)
endif()

# vcpkg ships dynamic DLLs; local runs and Catch test discovery need them
# next to the executables (exe dir is always first in the DLL search order).
function(deepsuki_qqnt_copy_runtime_dlls target)
    if(NOT WIN32)
        return()
    endif()
    # Trantor itself also imports libssl, even when the probe uses plain TCP.
    foreach(_dll libcrypto-3-x64.dll libssl-3-x64.dll trantor.dll z.dll cares.dll)
        set(_src "")
        foreach(_prefix IN LISTS CMAKE_PREFIX_PATH)
            foreach(_sub debug/bin bin)
                if(_src STREQUAL "" AND EXISTS "${_prefix}/${_sub}/${_dll}")
                    set(_src "${_prefix}/${_sub}/${_dll}")
                endif()
            endforeach()
        endforeach()
        if(NOT _src STREQUAL "")
            add_custom_command(TARGET ${target} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_src}" "$<TARGET_FILE_DIR:${target}>")
        endif()
    endforeach()
endfunction()

if(DEEPSUKI_QQNT_BUILD_TOOLS)
    add_executable(qqnt_probe tools/qqnt_probe.cpp)
    target_link_libraries(qqnt_probe PRIVATE DeepSuki::QQNT)
    deepsuki_qqnt_copy_runtime_dlls(qqnt_probe)
    if(COMMAND deepsuki_apply_warnings)
        deepsuki_apply_warnings(qqnt_probe)
    endif()

    add_executable(qqnt_onebot tools/qqnt_onebot.cpp)
    target_link_libraries(qqnt_onebot PRIVATE DeepSuki::QQNT)
    deepsuki_qqnt_copy_runtime_dlls(qqnt_onebot)
    if(COMMAND deepsuki_apply_warnings)
        deepsuki_apply_warnings(qqnt_onebot)
    endif()
endif()

if(DEEPSUKI_QQNT_BUILD_TESTS)
    find_package(Catch2 3 CONFIG REQUIRED)
    add_executable(deepsuki_qqnt_tests
        tests/test_crypto.cpp
        tests/test_console_logger.cpp
        tests/test_codec.cpp
        tests/test_credentials.cpp
        tests/test_extensions_milky_native.cpp
        tests/test_login_reply.cpp
        tests/test_messaging_and_contacts.cpp
        tests/test_onebot11_server.cpp
        tests/test_onebot_config.cpp
        tests/test_qr_login_flow.cpp
        tests/test_session_lifecycle.cpp
        tests/test_sign.cpp
        tests/test_wtlogin.cpp
        tests/test_media_stack.cpp
    )
    target_link_libraries(deepsuki_qqnt_tests PRIVATE DeepSuki::QQNT Catch2::Catch2WithMain)
    target_include_directories(deepsuki_qqnt_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests")
    deepsuki_qqnt_copy_runtime_dlls(deepsuki_qqnt_tests)
    if(COMMAND deepsuki_apply_warnings)
        deepsuki_apply_warnings(deepsuki_qqnt_tests)
    endif()
    include(Catch)
    # The hidden live cross-check consumes sensitive values through stdin and
    # is run only when explicitly selected, never by ordinary CTest discovery.
    catch_discover_tests(deepsuki_qqnt_tests TEST_SPEC "~[.]" PROPERTIES TIMEOUT 30)

    if(DEEPSUKI_QQNT_BUILD_TOOLS)
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(Python3_Interpreter_FOUND)
            add_test(NAME qqnt_probe_integration
                COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_probe_integration.py"
                    "$<TARGET_FILE:qqnt_probe>")
            set_tests_properties(qqnt_probe_integration PROPERTIES TIMEOUT 60)
            add_test(NAME qqnt_config_integration
                COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_config_integration.py"
                    "$<TARGET_FILE:qqnt_onebot>")
            set_tests_properties(qqnt_config_integration PROPERTIES TIMEOUT 30)
        endif()
    endif()
endif()
