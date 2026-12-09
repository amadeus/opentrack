if(WIN32)
    # https://www.nuget.org/packages/Tobii.StreamEngine.Native/
    set(SDK_TOBII "" CACHE PATH "Tobii Stream Engine path")
endif()
if(WIN32 AND SDK_TOBII)
    otr_module(tracker-tobii)
    add_executable(opentrack-tobii-session gamehub/main.cpp)
    target_link_libraries(opentrack-tobii-session PRIVATE Qt6::Core user32 setupapi)
    add_executable(tobii-settings-test EXCLUDE_FROM_ALL gamehub/settings-test.cpp)
    target_link_libraries(tobii-settings-test PRIVATE Qt6::Core)
    install(TARGETS opentrack-tobii-session RUNTIME DESTINATION "${opentrack-bin}")
    add_dependencies(${self} opentrack-tobii-session)

    if("${CMAKE_SIZEOF_VOID_P}" STREQUAL "4")
        set(arch "x86")
    else()
        set(arch "x64")
    endif()

    target_include_directories(${self} SYSTEM PRIVATE "${SDK_TOBII}/include")
    target_link_directories(${self} PRIVATE "${SDK_TOBII}/lib/${arch}")

    set(dll "${SDK_TOBII}/lib/${arch}/tobii_stream_engine.dll")
    set(lib tobii_stream_engine.lib)

    target_link_libraries(${self} PRIVATE ${lib})
    install(FILES ${dll} DESTINATION ${opentrack-libexec})
endif()
