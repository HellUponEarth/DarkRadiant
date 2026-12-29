# The connection runs over a local socket, which is in a part of wxWidgets that nothing else here uses
find_package(wxWidgets REQUIRED COMPONENTS net base core gl)

add_library(claude MODULE
            CameraPicture.cpp
            Json.cpp
            MapTools.cpp
            plugin.cpp
            Server.cpp)
target_compile_options(claude PUBLIC ${SIGC_CFLAGS})
target_link_libraries(claude PUBLIC wxutil scene math ${wxWidgets_LIBRARIES} ${GLEW_LIBRARIES} ${GL_LIBRARIES})
set_target_properties(claude PROPERTIES LIBRARY_OUTPUT_DIRECTORY "${DR_STAGING_PLUGINSDIR}")
