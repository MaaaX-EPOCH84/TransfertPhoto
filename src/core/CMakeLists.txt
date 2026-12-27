# La logique de l'application, sans aucune dépendance graphique, pour être testée seule.
add_library(transfertphoto_core STATIC
    byte_compare.cpp
    byte_compare.hpp
    cleanup.cpp
    cleanup.hpp
    companion.cpp
    companion.hpp
    dating.cpp
    dating.hpp
    deleter.cpp
    deleter.hpp
    destination.cpp
    destination.hpp
    destination_path.cpp
    destination_path.hpp
    device.cpp
    device.hpp
    device_reading.cpp
    device_reading.hpp
    duplicate_decisions.cpp
    duplicate_decisions.hpp
    duplicate_situations.cpp
    duplicate_situations.hpp
    duplicates.cpp
    duplicates.hpp
    directory_source.cpp
    directory_source.hpp
    entry_filter.cpp
    entry_filter.hpp
    file_hash.cpp
    file_hash.hpp
    heif_image.cpp
    heif_image.hpp
    implausible_date.cpp
    implausible_date.hpp
    inventory.cpp
    inventory.hpp
    journal.cpp
    journal.hpp
    local_date_time.cpp
    local_date_time.hpp
    media_format.cpp
    media_format.hpp
    media_signature.cpp
    media_signature.hpp
    name_date.cpp
    name_date.hpp
    object_source.cpp
    object_source.hpp
    patient_source.cpp
    patient_source.hpp
    photo_date.cpp
    photo_date.hpp
    preview.cpp
    preview.hpp
    rgb_image.cpp
    rgb_image.hpp
    safe_copy.cpp
    safe_copy.hpp
    series.cpp
    series.hpp
    session.cpp
    session.hpp
    settings.cpp
    settings.hpp
    source.cpp
    source.hpp
    source_io.cpp
    source_io.hpp
    tiff_structure.cpp
    tiff_structure.hpp
    transfer.cpp
    transfer.hpp
    transfer_plan.cpp
    transfer_plan.hpp
    trash.cpp
    trash.hpp
    version.cpp
    version.hpp
    video_date.cpp
    video_date.hpp
    video_frame.cpp
    video_frame.hpp
    visual_fingerprint.cpp
    visual_fingerprint.hpp
    webp_image.cpp
    webp_image.hpp
    wpd_values.cpp
    wpd_values.hpp)
add_library(transfertphoto::core ALIAS transfertphoto_core)

target_compile_features(transfertphoto_core PUBLIC cxx_std_20)
target_include_directories(transfertphoto_core PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_compile_definitions(transfertphoto_core
    PRIVATE TRANSFERTPHOTO_VERSION="${PROJECT_VERSION}")
# Exiv2 en PUBLIC : source_io.hpp expose ses types.
target_link_libraries(transfertphoto_core
    PUBLIC transfertphoto::exiv2
    PRIVATE transfertphoto::xxhash transfertphoto::webp transfertphoto::heif transfertphoto::ffmpeg
            transfertphoto_warnings)

# Les appareils montés par GVFS n'existent que sous Linux.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(transfertphoto_core PRIVATE gvfs_devices.cpp gvfs_devices.hpp)
endif()

# La corbeille : Foundation sous macOS (un fichier Objective-C++), le shell
# et COM sous Windows ; sous Linux, rien à lier.
if(APPLE)
    enable_language(OBJCXX)
    # target_compile_features() ne parle que du C++ : la norme de
    # l'Objective-C++ se dit à part.
    set_target_properties(transfertphoto_core PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
    # Les téléphones et appareils photo, par ImageCaptureCore.
    target_sources(transfertphoto_core PRIVATE icc_devices.hpp icc_devices.mm icc_hub.hpp trash_mac.mm)
    target_link_libraries(transfertphoto_core PRIVATE "-framework Foundation" "-framework ImageCaptureCore")
elseif(WIN32)
    target_link_libraries(transfertphoto_core PRIVATE ole32 shell32 uuid)
    # Les téléphones et appareils photo : WPD par COM, leur liste par le
    # gestionnaire Plug and Play.
    target_sources(transfertphoto_core PRIVATE wpd_devices.cpp wpd_devices.hpp wpd_session.cpp wpd_session.hpp)
    target_link_libraries(transfertphoto_core PRIVATE cfgmgr32)
endif()
