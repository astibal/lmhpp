cmake_minimum_required(VERSION 3.19)
project(lmhttpdcpp CXX)

set(CMAKE_CXX_STANDARD 17)

find_package(Threads REQUIRED)

add_library(lmhpp STATIC src/request_guards.cpp src/endpoint.cpp src/access.cpp src/deferred_endpoint.cpp)
add_library(lmhpp::lmhpp ALIAS lmhpp)
set_target_properties(lmhpp PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(lmhpp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(lmhpp PUBLIC cxx_std_17)
target_link_libraries(lmhpp PUBLIC microhttpd Threads::Threads)

add_executable(sample1 examples/sample1.cpp)
target_link_libraries(sample1 PRIVATE lmhpp::lmhpp)
option(LMHPP_BUILD_RECIPES "Build small feature examples" OFF)
if(LMHPP_BUILD_RECIPES)
    set(lmhpp_recipes
        01_hello
        02_routing
        03_metadata
        04_bearer
        05_responses
        06_headers
        07_upload
        08_native_limits
        09_guards
        10_statistics
        11_pool
        12_tls
        13_listener
        14_bind_and_allowlist
        15_connection_timeout
        16_lifecycle
        17_legacy_controller
        18_blocking_start
        19_streaming_controller
        20_endpoint_hooks
        21_access_check
        22_suspend_resume
    )
    foreach(recipe IN LISTS lmhpp_recipes)
        add_executable(example_${recipe} examples/recipes/${recipe}.cpp)
        target_link_libraries(example_${recipe} PRIVATE lmhpp::lmhpp)
    endforeach()
endif()
# Keep a parent's test policy independent from LMHPP's optional suite.
set(lmhpp_tests_default OFF)
if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    include(CTest)
    set(lmhpp_tests_default ${BUILD_TESTING})
endif()
option(LMHPP_BUILD_TESTING "Build LMHPP tests" ${lmhpp_tests_default})
if(LMHPP_BUILD_TESTING)
    enable_testing()
    # Case lists are generated at configure time; rediscover them after edits.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        tests/suspend_http.py tests/deferred_http.py tests/endpoint_http.py tests/http_matrix.py)
    find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
    add_test(NAME unit.build.integration COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/build_integration.py ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_COMMAND})
    set_tests_properties(unit.build.integration PROPERTIES TIMEOUT 180)
    add_executable(qol_tests tests/qol.cpp)
    target_link_libraries(qol_tests PRIVATE lmhpp::lmhpp)
    add_test(NAME unit.response COMMAND qol_tests response)
    add_test(NAME unit.request COMMAND qol_tests request)
    add_test(NAME http.request COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/request_http.py $<TARGET_FILE:qol_tests>)
    add_executable(security_tests tests/security.cpp)
    target_link_libraries(security_tests PRIVATE lmhpp::lmhpp)
    add_test(NAME http.security COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/security_http.py $<TARGET_FILE:security_tests>)
    add_executable(guards_tests tests/guards.cpp)
    target_link_libraries(guards_tests PRIVATE lmhpp::lmhpp)
    add_test(NAME http.guards COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/guards_http.py $<TARGET_FILE:guards_tests>)
    add_test(NAME http.exhaustion COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/guards_http.py $<TARGET_FILE:guards_tests> --exhaustion)
    add_executable(listener_tests tests/listener.cpp)
    target_link_libraries(listener_tests PRIVATE lmhpp::lmhpp)
    add_test(NAME http.listener COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/listener_http.py $<TARGET_FILE:listener_tests>)
    add_executable(suspend_tests tests/suspend.cpp)
    target_link_libraries(suspend_tests PRIVATE lmhpp::lmhpp)
    execute_process(COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/suspend_http.py --list
        OUTPUT_VARIABLE suspend_cases OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    foreach(suspend_case IN LISTS suspend_cases)
        add_test(NAME http.suspend.${suspend_case} COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/suspend_http.py $<TARGET_FILE:suspend_tests> ${suspend_case})
        set_tests_properties(http.suspend.${suspend_case} PROPERTIES TIMEOUT 20)
    endforeach()
    add_executable(deferred_tests tests/deferred.cpp)
    target_link_libraries(deferred_tests PRIVATE lmhpp::lmhpp)
    add_test(NAME unit.deferred COMMAND deferred_tests --unit)
    execute_process(COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/deferred_http.py --list
        OUTPUT_VARIABLE deferred_cases OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    foreach(deferred_case IN LISTS deferred_cases)
        add_test(NAME http.deferred.${deferred_case} COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/deferred_http.py $<TARGET_FILE:deferred_tests> ${deferred_case})
        set_tests_properties(http.deferred.${deferred_case} PROPERTIES TIMEOUT 20)
    endforeach()
    add_executable(endpoint_tests tests/endpoint.cpp)
    target_link_libraries(endpoint_tests PRIVATE lmhpp::lmhpp)
    add_test(NAME unit.endpoint COMMAND endpoint_tests --unit)
    execute_process(COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/endpoint_http.py --list
        OUTPUT_VARIABLE endpoint_cases OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    foreach(endpoint_case IN LISTS endpoint_cases)
        add_test(NAME http.endpoint.${endpoint_case} COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/endpoint_http.py $<TARGET_FILE:endpoint_tests> ${endpoint_case})
        set_tests_properties(http.endpoint.${endpoint_case} PROPERTIES TIMEOUT 30)
    endforeach()
    add_executable(unit_matrix tests/unit_matrix.cpp)
    target_link_libraries(unit_matrix PRIVATE lmhpp::lmhpp)
    add_test(NAME unit.contract COMMAND unit_matrix)
    add_executable(matrix_server tests/matrix_server.cpp)
    target_link_libraries(matrix_server PRIVATE lmhpp::lmhpp)
    execute_process(COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/http_matrix.py --list
        OUTPUT_VARIABLE matrix_cases OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    foreach(matrix_case IN LISTS matrix_cases)
        add_test(NAME http.matrix.${matrix_case} COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/http_matrix.py $<TARGET_FILE:matrix_server> ${matrix_case})
        set_tests_properties(http.matrix.${matrix_case} PROPERTIES TIMEOUT 30)
    endforeach()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        add_executable(startup_faults tests/startup_faults.cpp)
        target_link_libraries(startup_faults PRIVATE lmhpp::lmhpp)
        target_link_options(startup_faults PRIVATE
            -Wl,--wrap=socket -Wl,--wrap=setsockopt -Wl,--wrap=bind -Wl,--wrap=listen
            -Wl,--wrap=nanosleep -Wl,--wrap=MHD_start_daemon -Wl,--wrap=MHD_create_response_from_buffer)
        foreach(fault socket configure interface bind listen start duplicate response)
            add_test(NAME unit.faults.${fault} COMMAND startup_faults ${fault})
            set_tests_properties(unit.faults.${fault} PROPERTIES TIMEOUT 10)
        endforeach()
    endif()
    if(LMHPP_BUILD_RECIPES)
        foreach(recipe IN LISTS lmhpp_recipes)
            add_test(NAME http.examples.${recipe} COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/examples_http.py $<TARGET_FILE:example_${recipe}> ${recipe})
            set_tests_properties(http.examples.${recipe} PROPERTIES TIMEOUT 30)
        endforeach()
    endif()
    set_tests_properties(http.listener PROPERTIES TIMEOUT 30)
    set_tests_properties(http.exhaustion PROPERTIES TIMEOUT 15)
    set_tests_properties(http.guards PROPERTIES TIMEOUT 60)
    set_tests_properties(http.security PROPERTIES TIMEOUT 45)
    set_tests_properties(http.request PROPERTIES TIMEOUT 30)
endif()
