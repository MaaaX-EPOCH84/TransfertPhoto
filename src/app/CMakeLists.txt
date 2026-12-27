add_executable(TransfertPhoto WIN32 MACOSX_BUNDLE
    labels.cpp
    labels.hpp
    main.cpp
    main_frame.cpp
    main_frame.hpp
    photo_viewer.cpp
    photo_viewer.hpp
    question_dialogs.cpp
    question_dialogs.hpp
    recap_dialog.cpp
    recap_dialog.hpp
    result_dialog.cpp
    result_dialog.hpp
    series_dialog.cpp
    series_dialog.hpp
    text.hpp
    thumbnail_grid.cpp
    thumbnail_grid.hpp
    thumbnails.cpp
    thumbnails.hpp)

# L'analyse et le transfert tournent dans un fil à part.
find_package(Threads REQUIRED)

target_link_libraries(TransfertPhoto PRIVATE
    transfertphoto::core
    transfertphoto_warnings
    wx::core
    wx::base
    Threads::Threads)

set_target_properties(TransfertPhoto PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in"
    MACOSX_BUNDLE_BUNDLE_NAME "TransfertPhoto"
    MACOSX_BUNDLE_GUI_IDENTIFIER "io.github.maaax-epoch84.transfertphoto"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")

if(WIN32)
    # Le script de ressources apporte le manifeste de wxWidgets : contrôles
    # au thème du système et prise en compte de la densité de chaque écran.
    target_sources(TransfertPhoto PRIVATE app.rc)
    target_compile_definitions(TransfertPhoto PRIVATE wxUSE_DPI_AWARE_MANIFEST=2)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # GTK reste une dépendance du système ; le runtime C++ n'a pas à l'être.
    target_link_options(TransfertPhoto PRIVATE -static-libstdc++ -static-libgcc)
endif()
