option(TREBLOTRON_BUILD_COURSE_EDITOR "Build the desktop Mini Golf course editor" ON)
if(TREBLOTRON_BUILD_COURSE_EDITOR)
    add_executable(TreblotronCourseEditor
        editor/main.cpp editor/editor.cpp editor/document.cpp
        ${TREBLOTRON_WIN_RESOURCES})
    treblotron_configure_target(TreblotronCourseEditor)
    target_link_libraries(TreblotronCourseEditor PRIVATE TreblotronRuntime)
    # The host stages shared fonts and runtime libraries for both executables.
    add_dependencies(TreblotronCourseEditor ${PRJ_NAME})
    install(TARGETS TreblotronCourseEditor
        RUNTIME DESTINATION ${TREBLOTRON_INSTALL_BIN} COMPONENT treblotron)
endif()
