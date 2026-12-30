add_library(cutscene MODULE
            ActorHead.cpp
            Cutscene.cpp
            CutsceneEditor.cpp
            CutscenePanel.cpp
            GameFiles.cpp
            PathLines.cpp
            plugin.cpp
            TimelineView.cpp)
target_compile_options(cutscene PUBLIC ${SIGC_CFLAGS})
target_link_libraries(cutscene PUBLIC wxutil scene math)
set_target_properties(cutscene PROPERTIES LIBRARY_OUTPUT_DIRECTORY "${DR_STAGING_PLUGINSDIR}")
