if (NOT TARGET HuxerUI::testing)
    if (HUXERUI_HOME)
        find_package(HuxerUI CONFIG QUIET COMPONENTS testing
                PATHS "${HUXERUI_HOME}"
                NO_DEFAULT_PATH
                NO_CMAKE_FIND_ROOT_PATH)
    else ()
        find_package(HuxerUI CONFIG QUIET COMPONENTS testing)
    endif ()
endif ()

if (TARGET HuxerUI::huxerui_static)
    set(SYSTEMCONTACTS_TEST_FRAMEWORK HuxerUI::huxerui_static)
else ()
    set(SYSTEMCONTACTS_TEST_FRAMEWORK HuxerUI::huxerui)
endif ()

add_executable(system_contacts_android_codec_tests android_contacts_codec.cpp)
target_include_directories(system_contacts_android_codec_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src"
        "${PROJECT_SOURCE_DIR}/platform/android/src/main/cpp")
target_link_libraries(system_contacts_android_codec_tests PRIVATE HuxerUI::SystemContacts ${SYSTEMCONTACTS_TEST_FRAMEWORK})
target_compile_features(system_contacts_android_codec_tests PRIVATE cxx_std_20)
if (NOT IOS AND NOT ANDROID AND NOT EMSCRIPTEN)
    add_test(NAME system_contacts_android_codec COMMAND system_contacts_android_codec_tests)
endif ()

if (TARGET HuxerUI::testing)
    add_executable(system_contacts_contract_tests system_contacts_contract.cpp)
    target_include_directories(system_contacts_contract_tests PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(system_contacts_contract_tests PRIVATE HuxerUI::SystemContacts HuxerUI::testing)
    target_compile_features(system_contacts_contract_tests PRIVATE cxx_std_20)
    if (EMSCRIPTEN)
        target_link_options(system_contacts_contract_tests PRIVATE "-sALLOW_MEMORY_GROWTH=1")
    elseif (NOT IOS AND NOT ANDROID)
        add_test(NAME system_contacts_contract COMMAND system_contacts_contract_tests)
    endif ()

    if (WIN32)
        add_executable(system_contacts_windows_tests windows_contacts.cpp)
        target_link_libraries(system_contacts_windows_tests PRIVATE HuxerUI::SystemContacts HuxerUI::testing)
        target_compile_features(system_contacts_windows_tests PRIVATE cxx_std_20)
        add_test(NAME system_contacts_windows COMMAND system_contacts_windows_tests)
    endif ()

    if (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ANDROID)
        add_executable(system_contacts_linux_tests linux_contacts.cpp)
        target_link_libraries(system_contacts_linux_tests PRIVATE HuxerUI::SystemContacts HuxerUI::testing)
        target_compile_features(system_contacts_linux_tests PRIVATE cxx_std_20)
        add_test(NAME system_contacts_linux COMMAND system_contacts_linux_tests)
    endif ()

    if (APPLE)
        add_executable(system_contacts_apple_tests apple_contacts.mm)
        set_source_files_properties(apple_contacts.mm PROPERTIES LANGUAGE OBJCXX COMPILE_OPTIONS "-fobjc-arc")
        set_target_properties(system_contacts_apple_tests PROPERTIES OBJCXX_STANDARD 20)
        target_include_directories(system_contacts_apple_tests PRIVATE
                "${PROJECT_SOURCE_DIR}/src"
                "${PROJECT_SOURCE_DIR}/src")
        target_link_libraries(system_contacts_apple_tests PRIVATE
                HuxerUI::SystemContacts HuxerUI::testing "-framework Foundation" "-framework Contacts")
        if (NOT IOS)
            add_test(NAME system_contacts_apple COMMAND system_contacts_apple_tests)
        endif ()
    endif ()

    if (ANDROID)
        add_executable(system_contacts_android_tests android_contacts.cpp)
        target_link_libraries(system_contacts_android_tests PRIVATE HuxerUI::SystemContacts HuxerUI::testing)
        target_compile_features(system_contacts_android_tests PRIVATE cxx_std_20)
    endif ()

    if (EMSCRIPTEN)
        add_executable(system_contacts_web_tests web_contacts.cpp)
        target_link_libraries(system_contacts_web_tests PRIVATE HuxerUI::SystemContacts HuxerUI::testing)
        target_compile_features(system_contacts_web_tests PRIVATE cxx_std_20)
        target_link_options(system_contacts_web_tests PRIVATE
                "-sASYNCIFY=1"
                "-sALLOW_MEMORY_GROWTH=1"
                "-sEXPORTED_FUNCTIONS=['_main','_huxeruiSystemContactsWebCaps','_huxeruiSystemContactsWebPick']")
        set_target_properties(system_contacts_web_tests PROPERTIES SUFFIX ".mjs")
        find_program(SYSTEMCONTACTS_EMSCRIPTEN_NODE node)
        if (SYSTEMCONTACTS_EMSCRIPTEN_NODE)
            add_test(NAME system_contacts_web
                    COMMAND "${SYSTEMCONTACTS_EMSCRIPTEN_NODE}"
                            "${CMAKE_CURRENT_SOURCE_DIR}/run_web_wasm_tests.mjs"
                            "$<TARGET_FILE:system_contacts_web_tests>")
        endif ()
    endif ()
endif ()

find_program(SYSTEMCONTACTS_NODE_EXECUTABLE node)
if (SYSTEMCONTACTS_NODE_EXECUTABLE AND NOT IOS AND NOT ANDROID)
    add_test(NAME system_contacts_web_contract
            COMMAND "${SYSTEMCONTACTS_NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/web_contacts_contract.cjs")
endif ()
