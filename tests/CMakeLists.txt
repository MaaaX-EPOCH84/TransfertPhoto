include(FetchContent)

# Catch2, compilé avec le projet. Étiquette précise : une branche rendrait la
# construction non reproductible. Git est requis (installé dans la CI).
# Catch2 doit être compilé dans la même norme que les tests : en C++14, sous
# MSVC et Apple Clang, il n'affiche pas les std::string_view, et l'édition de
# liens échoue. La portée est celle de ce répertoire.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

FetchContent_Declare(Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG v3.16.1
    GIT_SHALLOW TRUE
    SYSTEM
    EXCLUDE_FROM_ALL)
FetchContent_MakeAvailable(Catch2)

# Fournit catch_discover_tests().
list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)

add_executable(transfertphoto_tests
    byte_compare_test.cpp
    cleanup_test.cpp
    colours.hpp
    companion_test.cpp
    dating_test.cpp
    destination_path_test.cpp
    destination_test.cpp
    device_end_to_end_test.cpp
    device_reading_test.cpp
    device_test.cpp
    duplicate_decisions_test.cpp
    duplicate_situations_test.cpp
    duplicates_end_to_end_test.cpp
    duplicates_test.cpp
    directory_source_test.cpp
    entry_filter_test.cpp
    exif_samples.hpp
    exiv2_test.cpp
    failing_source.hpp
    fake_deleter.hpp
    fake_device.hpp
    fake_objects.hpp
    ffmpeg_test.cpp
    file_hash_test.cpp
    heif_image_test.cpp
    implausible_date_test.cpp
    inventory_test.cpp
    journal_test.cpp
    local_date_time_test.cpp
    media_format_test.cpp
    media_signature_test.cpp
    memory_source.hpp
    name_date_test.cpp
    object_source_test.cpp
    patient_source_test.cpp
    photo_date_test.cpp
    preview_test.cpp
    raw_samples.hpp
    rgb_image_test.cpp
    safe_copy_test.cpp
    series_test.cpp
    session_test.cpp
    settings_test.cpp
    source_io_test.cpp
    test_files.hpp
    tiff_structure_test.cpp
    transfer_end_to_end_test.cpp
    transfer_plan_test.cpp
    transfer_test.cpp
    trash_test.cpp
    version_test.cpp
    video_date_test.cpp
    video_frame_test.cpp
    video_samples.hpp
    visual_fingerprint_test.cpp
    webp_image_test.cpp
    wpd_values_test.cpp)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(transfertphoto_tests PRIVATE gvfs_devices_test.cpp)
elseif(WIN32)
    target_sources(transfertphoto_tests PRIVATE fake_wpd.hpp wpd_test.cpp)
elseif(APPLE)
    enable_language(OBJCXX)
    set_target_properties(transfertphoto_tests PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
    target_sources(transfertphoto_tests PRIVATE icc_test.mm)
endif()
target_link_libraries(transfertphoto_tests PRIVATE
    transfertphoto::core
    transfertphoto::exiv2
    transfertphoto_warnings
    Catch2::Catch2WithMain
    # Pour fabriquer les WebP des essais : l'encodeur, et libwebpmux pour les
    # animations et le bloc EXIF.
    transfertphoto::webp
    libwebpmux
    # ffmpeg_test.cpp appelle FFmpeg directement.
    transfertphoto::ffmpeg)
target_compile_definitions(transfertphoto_tests
    PRIVATE EXPECTED_VERSION="${PROJECT_VERSION}"
            # Échantillons versionnés, trop gros ou trop particuliers pour
            # être fabriqués pendant le test (vidéos).
            TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")

# Un test CTest par cas Catch2 : un échec se lit par son nom dans la CI.
catch_discover_tests(transfertphoto_tests)
