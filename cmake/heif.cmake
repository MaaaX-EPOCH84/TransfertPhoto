# libheif, pour décoder les photos HEIC, HEIF et le .hif des boîtiers Canon.
# Licence LGPL 3.0 ou ultérieure (COPYING), compatible avec la nôtre.
#
# Archive de release publiée avec la version sur GitHub : elle n'est pas
# signée, j'en ai figé l'empreinte.
#
# Le HEVC des images est décodé par le greffon FFmpeg de libheif, compilé
# dans la bibliothèque (pas de chargement de greffons) et lié au FFmpeg
# réduit de cmake/ffmpeg.cmake : ni libde265, ni aucun autre codec. À
# inclure après cmake/ffmpeg.cmake.

include(FetchContent)

FetchContent_Declare(libheif
    URL https://github.com/strukturag/libheif/releases/download/v1.23.7/libheif-1.23.7.tar.gz
    URL_HASH SHA256=f7483e818503ea6224c8863e4a56ac02c7089021a98472c811c12aa19faf2475
    SYSTEM
    EXCLUDE_FROM_ALL)

# Un bloc, pour que ces réglages restent ceux de libheif.
block()
    # Aucun codec que le nôtre, aucun outil, rien d'autre à aller chercher
    # sur la machine.
    foreach(codec IN ITEMS LIBDE265 X265 KVAZAAR UVG266 VVDEC VVENC X264 OpenH264_DECODER DAV1D
                           AOM_DECODER AOM_ENCODER SvtEnc RAV1E JPEG_DECODER JPEG_ENCODER
                           OpenJPEG_ENCODER OpenJPEG_DECODER OPENJPH_ENCODER)
        set(WITH_${codec} OFF)
    endforeach()
    set(WITH_FFMPEG_DECODER ON)
    set(WITH_FFMPEG_DECODER_PLUGIN OFF)
    set(ENABLE_PLUGIN_LOADING OFF)
    set(WITH_LIBSHARPYUV OFF)
    set(WITH_UNCOMPRESSED_CODEC OFF)
    set(WITH_HEADER_COMPRESSION OFF)
    set(WITH_EXAMPLES OFF)
    set(WITH_GDK_PIXBUF OFF)
    set(WITH_FUZZERS OFF)
    set(BUILD_TESTING OFF)
    set(BUILD_DOCUMENTATION OFF)
    set(BUILD_SHARED_LIBS OFF)
    # libheif ajoute -Werror à toute sa compilation quand on le demande au
    # projet ; son code n'est pas le nôtre.
    set(CMAKE_COMPILE_WARNING_AS_ERROR OFF)

    # Son module de recherche irait trouver un FFmpeg du système avant le
    # nôtre : je lui donne d'avance les chemins de celui-ci.
    foreach(lib IN ITEMS avcodec avutil)
        set(FFMPEG_${lib}_INCLUDE_DIR "${transfertphoto_ffmpeg_prefix}/include")
        set(FFMPEG_${lib}_LIBRARY
            "${transfertphoto_ffmpeg_prefix}/lib/${transfertphoto_ffmpeg_libpref}${lib}${transfertphoto_ffmpeg_libsuf}")
    endforeach()

    FetchContent_MakeAvailable(libheif)
endblock()

if(NOT TARGET heif)
    message(FATAL_ERROR "libheif : la cible heif n'a pas été créée")
endif()
set_target_properties(heif PROPERTIES COMPILE_WARNING_AS_ERROR OFF)
# Bibliothèque statique : sans cela, sous Windows, ses en-têtes déclarent
# leurs fonctions importées d'une DLL.
target_compile_definitions(heif PUBLIC LIBHEIF_STATIC_BUILD)

# libheif ne connaît de FFmpeg que ses fichiers .a ; les bibliothèques du
# système qu'il réclame viennent de transfertphoto::ffmpeg, lié après.
add_library(transfertphoto_heif INTERFACE)
target_link_libraries(transfertphoto_heif INTERFACE heif transfertphoto::ffmpeg)
# Ses en-têtes publics ne sont déclarés que pour l'installation : ceux des
# sources, et heif_version.h, écrit à la configuration dans la construction.
FetchContent_GetProperties(libheif SOURCE_DIR transfertphoto_heif_source BINARY_DIR transfertphoto_heif_binary)
target_include_directories(transfertphoto_heif SYSTEM INTERFACE
    "${transfertphoto_heif_source}/libheif/api" "${transfertphoto_heif_binary}")
unset(transfertphoto_heif_source)
unset(transfertphoto_heif_binary)
add_library(transfertphoto::heif ALIAS transfertphoto_heif)
