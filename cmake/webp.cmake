# libwebp, pour décoder les photos WebP, que wxWidgets 3.2 ne lit pas.
# Licence BSD-3-Clause (COPYING), plus une licence de brevets de Google
# (PATENTS), compatibles avec la nôtre.
#
# Archive de release, comme zlib : signée par la clé de publication WebP
# (6B0E6B70976DE303EDF2F601F9C3D6BDB8232B5D), signature vérifiée avant d'en
# figer l'empreinte.
#
# Le cœur ne prend que le décodeur (webp) et le démultiplexeur (webpdemux),
# pour la première image d'un WebP animé. Les tests prennent en plus
# l'encodeur et libwebpmux pour fabriquer leurs WebP.

include(FetchContent)

# Aucun outil ni exemple : ils iraient chercher libpng, libjpeg, giflib,
# OpenGL ou SDL2 sur la machine.
foreach(tool IN ITEMS ANIM_UTILS CWEBP DWEBP GIF2WEBP IMG2WEBP VWEBP WEBPINFO WEBPMUX EXTRAS WEBP_JS FUZZTEST)
    set(WEBP_BUILD_${tool} OFF CACHE BOOL "" FORCE)
endforeach()
set(WEBP_BUILD_LIBWEBPMUX ON CACHE BOOL "" FORCE)
# Les vignettes sont décodées une à une dans un fil à part : le décodeur
# n'a pas besoin des siens, ni de pthread.
set(WEBP_USE_THREAD OFF CACHE BOOL "" FORCE)
# Ne sert qu'à faire trouver aux outils des bibliothèques statiques.
set(WEBP_LINK_STATIC OFF CACHE BOOL "" FORCE)

# En binaire universel macOS, chaque essai SIMD de libwebp échoue sur une
# des deux architectures (SSE sur arm64, NEON sur x86_64). libwebp ajoute
# alors -mno-sse2 et consorts à toute sa compilation, ce qui casse la tranche
# x86_64 (math.h exige SSE2 pour _Float16). Ces essais-là sont donnés pour
# ratés d'avance : rien n'est ajouté, et libwebp se compile en C pur pour les
# deux architectures, sans ses fichiers SIMD.
if(APPLE AND CMAKE_OSX_ARCHITECTURES MATCHES ";")
    foreach(flag IN ITEMS -mno-avx2 -mno-sse4.1 -mno-sse2)
        set(FLAG_${flag} "" CACHE INTERNAL "")
    endforeach()
endif()

FetchContent_Declare(webp
    URL https://storage.googleapis.com/downloads.webmproject.org/releases/webp/libwebp-1.6.0.tar.gz
    URL_HASH SHA256=e4ab7009bf0629fd11982d4c2aa83964cf244cffba7347ecd39019a9e38c4564
    SYSTEM
    EXCLUDE_FROM_ALL)
# Sans type de construction, le CMake de libwebp force Release dans le
# cache, pour tout le projet : je remets ce qui y était.
get_property(transfertphoto_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
set(transfertphoto_build_type "${CMAKE_BUILD_TYPE}")
FetchContent_MakeAvailable(webp)
if(NOT transfertphoto_multi_config AND transfertphoto_build_type STREQUAL "")
    set(CMAKE_BUILD_TYPE "" CACHE STRING "" FORCE)
endif()
unset(transfertphoto_build_type)
unset(transfertphoto_multi_config)

set_target_properties(webp webpdemux libwebpmux sharpyuv webpdecode webpdspdecode webputilsdecode
                      webpencode webpdsp webputils
                      PROPERTIES COMPILE_WARNING_AS_ERROR OFF)

# webpdemux ne publie son chemin d'en-têtes qu'à l'installation ; il le
# reçoit de webp, à qui il est lié.
add_library(transfertphoto_webp INTERFACE)
target_link_libraries(transfertphoto_webp INTERFACE webpdemux webp)
add_library(transfertphoto::webp ALIAS transfertphoto_webp)
