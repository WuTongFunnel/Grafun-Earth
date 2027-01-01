cmake_minimum_required(VERSION 3.26)
project(GrafunEarth VERSION 1.0 LANGUAGES CXX C)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(GRAFUN_RUNTIME_DIR "${PROJECT_SOURCE_DIR}/bin" CACHE PATH "Grafun Earth runtime output")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE "${GRAFUN_RUNTIME_DIR}")
add_compile_options($<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory(vendor/glfw)
add_library(volk STATIC vendor/volk/volk.c)
target_include_directories(volk PUBLIC vendor/volk vendor/vulkan/include)
set(UI vendor/imgui)
add_library(gui STATIC ${UI}/imgui.cpp ${UI}/imgui_draw.cpp ${UI}/imgui_widgets.cpp
    ${UI}/imgui_tables.cpp ${UI}/backends/imgui_impl_glfw.cpp ${UI}/backends/imgui_impl_vulkan.cpp)
target_include_directories(gui PUBLIC ${UI} ${UI}/backends)
target_compile_definitions(gui PUBLIC IMGUI_IMPL_VULKAN_USE_VOLK GLFW_INCLUDE_NONE)
target_link_libraries(gui PUBLIC glfw volk)
find_program(GLSLANG NAMES glslangValidator glslang
    HINTS "$ENV{VULKAN_SDK}/Bin" "C:/Program Files/RenderDoc/plugins/spirv" REQUIRED)
file(GLOB GLSL_HEADERS CONFIGURE_DEPENDS shaders/*.glsl)
set(SPIRV "")
foreach(MODE realtime display skyview meter meter_reduce bloom camera_lens offline city_cloud)
    set(FILE "${PROJECT_SOURCE_DIR}/shaders/${MODE}.comp")
    set(OUT "${PROJECT_BINARY_DIR}/spv/${MODE}.spv")
    add_custom_command(OUTPUT "${OUT}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${PROJECT_BINARY_DIR}/spv"
        COMMAND "${GLSLANG}" -V --target-env vulkan1.1 -o "${OUT}" "${FILE}"
        DEPENDS "${FILE}" ${GLSL_HEADERS} VERBATIM)
    list(APPEND SPIRV "${OUT}")
endforeach()
add_custom_target(earth_shaders DEPENDS ${SPIRV})
add_executable(GrafunEarth WIN32 src/main.cpp src/renderer.cpp src/image.cpp)
add_dependencies(GrafunEarth earth_shaders)
target_include_directories(GrafunEarth PRIVATE vendor/glm)
target_compile_definitions(GrafunEarth PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(GrafunEarth PRIVATE gui windowscodecs ole32 oleaut32 oleacc shell32 winhttp)
if(MSVC)
    target_link_options(GrafunEarth PRIVATE "/MANIFESTINPUT:${PROJECT_SOURCE_DIR}/src/grafun.manifest")
endif()
add_custom_target(runtime ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:GrafunEarth>/shaders"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${SPIRV} "$<TARGET_FILE_DIR:GrafunEarth>/shaders"
    COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different "${PROJECT_SOURCE_DIR}/assets" "$<TARGET_FILE_DIR:GrafunEarth>/assets"
    DEPENDS GrafunEarth earth_shaders VERBATIM)
enable_testing()
add_executable(navigation_test tests/navigation.cpp)
set_target_properties(navigation_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY_RELEASE "${PROJECT_BINARY_DIR}/tests")
target_include_directories(navigation_test PRIVATE vendor/glm src)
add_test(NAME navigation COMMAND navigation_test)
add_executable(places_test tests/places.cpp)
set_target_properties(places_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY_RELEASE "${PROJECT_BINARY_DIR}/tests")
target_include_directories(places_test PRIVATE vendor/glm src)
add_test(NAME places COMMAND places_test "${PROJECT_SOURCE_DIR}/assets/places.bin")


