add_library(rpcsx-core
STATIC
    src/Config.cpp
)

# The watchdog supervises the host processes of the emulator.
if(WIN32)
    target_sources(rpcsx-core PRIVATE src/watchdog-windows.cpp)
else()
    target_sources(rpcsx-core PRIVATE src/watchdog.cpp)
endif()

target_include_directories(rpcsx-core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/..
)
target_link_libraries(rpcsx-core PUBLIC orbis::kernel rx rpcsx-gpu)
