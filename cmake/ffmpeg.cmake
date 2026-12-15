# FFmpeg, réduit à ce que demandent les vignettes vidéo : lire une image-clé
# d'une vidéo des conteneurs de la liste et la décoder. Licence LGPL 2.1 ou
# ultérieure (sans --enable-gpl), compatible avec la nôtre.
#
# Archive de release signée par la clé de publication FFmpeg
# (FCF986EA15E6E293A5644F10B4322F04D67658D8), signature vérifiée avant d'en
# figer l'empreinte.
#
# FFmpeg se construit par son configure et make, pas par CMake. Je le
# construis à la configuration, une fois, dans un dossier dont le nom porte
# une clé faite de la version, des options et du script : tant qu'elle ne
# change pas, il est repris tel quel. La CI garde ce dossier d'une exécution
# à l'autre (TRANSFERTPHOTO_FFMPEG_ROOT).
#
# Il faut un shell et make : ceux du système sous Linux et macOS, ceux de
# MSYS2 sous Windows, avec le compilateur de Visual Studio dans
# l'environnement (invite « x64 Native Tools »).

set(TRANSFERTPHOTO_FFMPEG_ROOT "${CMAKE_BINARY_DIR}/_ffmpeg" CACHE PATH
    "Dossier où FFmpeg est construit et gardé")
# Un chemin relatif donné par -D sans type, CMake le rend absolu depuis le
# dossier courant ; donné avec :PATH, il le garde relatif, et le script, qui
# change de dossier, ne s'y retrouverait plus : je le prends alors depuis le
# dossier de construction.
cmake_path(ABSOLUTE_PATH TRANSFERTPHOTO_FFMPEG_ROOT BASE_DIRECTORY "${CMAKE_BINARY_DIR}"
    NORMALIZE OUTPUT_VARIABLE transfertphoto_ffmpeg_root)

set(transfertphoto_ffmpeg_version 9.1)
set(transfertphoto_ffmpeg_sha256 1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433)

# Rien d'autre que ce qui sert : aucune bibliothèque externe détectée
# d'office (iconv l'est quand même, d'où son option), ni réseau, ni
# programme, ni filtre, ni encodeur. Le support des fils reste : sans lui,
# FFmpeg ne verrouille plus rien et ne doit pas servir dans un programme qui
# en a plusieurs, comme le nôtre. Il n'en lance aucun tant qu'on ne le lui
# demande pas. Assembleur x86 coupé : pas de nasm à installer.
set(transfertphoto_ffmpeg_options
    --disable-everything
    --disable-autodetect
    --disable-programs
    --disable-doc
    --disable-network
    --disable-avdevice
    --disable-avfilter
    --disable-swresample
    --disable-iconv
    --disable-x86asm
    --disable-debug
    --disable-shared
    --enable-static
    --enable-demuxer=mov,avi,matroska,mpegts
    --enable-decoder=h264,hevc,mpeg4,mjpeg
    --enable-parser=h264,hevc,mpeg4video,mjpeg)

set(transfertphoto_ffmpeg_libs avformat avcodec swscale avutil)

if(WIN32)
    set(transfertphoto_ffmpeg_system windows)
    # Sous MSVC, FFmpeg nomme ses bibliothèques avcodec.lib, sans « lib ».
    set(transfertphoto_ffmpeg_libpref "")
    set(transfertphoto_ffmpeg_libsuf .lib)
    set(transfertphoto_ffmpeg_cc cl)
elseif(APPLE)
    set(transfertphoto_ffmpeg_system macos)
    set(transfertphoto_ffmpeg_libpref lib)
    set(transfertphoto_ffmpeg_libsuf .a)
    set(transfertphoto_ffmpeg_cc clang)
else()
    set(transfertphoto_ffmpeg_system linux)
    set(transfertphoto_ffmpeg_libpref lib)
    set(transfertphoto_ffmpeg_libsuf .a)
    set(transfertphoto_ffmpeg_cc cc)
endif()
if(APPLE)
    set(transfertphoto_ffmpeg_archs "${CMAKE_OSX_ARCHITECTURES}")
    if(transfertphoto_ffmpeg_archs STREQUAL "")
        set(transfertphoto_ffmpeg_archs "${CMAKE_HOST_SYSTEM_PROCESSOR}")
    endif()
else()
    set(transfertphoto_ffmpeg_archs -)
endif()
set(transfertphoto_ffmpeg_macos_target "${CMAKE_OSX_DEPLOYMENT_TARGET}")
if(transfertphoto_ffmpeg_macos_target STREQUAL "")
    set(transfertphoto_ffmpeg_macos_target -)
endif()

set(transfertphoto_ffmpeg_script "${CMAKE_CURRENT_LIST_DIR}/ffmpeg_build.sh")
file(READ "${transfertphoto_ffmpeg_script}" transfertphoto_ffmpeg_script_text)
string(SHA256 transfertphoto_ffmpeg_key
    "${transfertphoto_ffmpeg_version}|${transfertphoto_ffmpeg_sha256}|${transfertphoto_ffmpeg_options}|${transfertphoto_ffmpeg_system}|${transfertphoto_ffmpeg_archs}|${transfertphoto_ffmpeg_macos_target}|${transfertphoto_ffmpeg_script_text}")
string(SUBSTRING "${transfertphoto_ffmpeg_key}" 0 12 transfertphoto_ffmpeg_key)
set(transfertphoto_ffmpeg_dir
    "${transfertphoto_ffmpeg_root}/ffmpeg-${transfertphoto_ffmpeg_version}-${transfertphoto_ffmpeg_key}")
set(transfertphoto_ffmpeg_prefix "${transfertphoto_ffmpeg_dir}/install")
# Écrit en dernier, une fois tout installé : une construction interrompue
# n'est jamais prise pour finie.
set(transfertphoto_ffmpeg_stamp "${transfertphoto_ffmpeg_dir}/fini")

# En fonction, pour que ses variables restent les siennes.
function(transfertphoto_build_ffmpeg)
    message(STATUS "FFmpeg ${transfertphoto_ffmpeg_version} : construction dans ${transfertphoto_ffmpeg_dir}")
    set(work "${transfertphoto_ffmpeg_dir}/work")
    file(REMOVE_RECURSE "${work}" "${transfertphoto_ffmpeg_prefix}")

    set(archive "${work}/ffmpeg-${transfertphoto_ffmpeg_version}.tar.xz")
    file(DOWNLOAD
        "https://ffmpeg.org/releases/ffmpeg-${transfertphoto_ffmpeg_version}.tar.xz"
        "${archive}"
        EXPECTED_HASH SHA256=${transfertphoto_ffmpeg_sha256}
        TLS_VERIFY ON
        STATUS status)
    list(GET status 0 code)
    if(NOT code EQUAL 0)
        message(FATAL_ERROR "FFmpeg : téléchargement en échec : ${status}")
    endif()
    file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${work}")
    set(src "${work}/ffmpeg-${transfertphoto_ffmpeg_version}")

    if(WIN32)
        # Le bash de MSYS2, pas celui de Git : il faut make à côté.
        find_program(TRANSFERTPHOTO_MSYS2_BASH bash
            PATHS C:/msys64/usr/bin NO_DEFAULT_PATH
            DOC "bash de MSYS2, pour construire FFmpeg")
        if(NOT TRANSFERTPHOTO_MSYS2_BASH)
            message(FATAL_ERROR "FFmpeg : bash de MSYS2 introuvable (TRANSFERTPHOTO_MSYS2_BASH)")
        endif()
        if(NOT DEFINED ENV{VSCMD_ARG_TGT_ARCH})
            message(FATAL_ERROR "FFmpeg : lancer CMake depuis l'invite « x64 Native Tools » de Visual Studio")
        endif()
        # Session de connexion, pour que /usr/bin passe devant ; le chemin de
        # Windows suit, avec cl et l'environnement de Visual Studio.
        set(shell ${CMAKE_COMMAND} -E env MSYS2_PATH_TYPE=inherit CHERE_INVOKING=1 MSYSTEM=MSYS
            "${TRANSFERTPHOTO_MSYS2_BASH}" -l)
    else()
        set(shell bash)
    endif()

    cmake_host_system_information(RESULT jobs QUERY NUMBER_OF_LOGICAL_CORES)
    execute_process(
        COMMAND ${shell} "${transfertphoto_ffmpeg_script}"
            "${src}" "${work}" "${transfertphoto_ffmpeg_prefix}" ${jobs}
            ${transfertphoto_ffmpeg_system} "${transfertphoto_ffmpeg_archs}"
            ${transfertphoto_ffmpeg_macos_target} ${transfertphoto_ffmpeg_cc}
            -- ${transfertphoto_ffmpeg_options}
        WORKING_DIRECTORY "${transfertphoto_ffmpeg_dir}"
        RESULT_VARIABLE result)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "FFmpeg : construction en échec (${result}), voir ci-dessus")
    endif()
    file(REMOVE_RECURSE "${work}")
    file(WRITE "${transfertphoto_ffmpeg_stamp}" "${transfertphoto_ffmpeg_version}\n")
endfunction()

if(NOT EXISTS "${transfertphoto_ffmpeg_stamp}")
    transfertphoto_build_ffmpeg()
endif()

# Les bibliothèques du système dont FFmpeg a besoin, lues dans ses fichiers
# pkg-config (lignes Libs et Libs.private : une construction seulement
# statique met tout dans la première), plutôt que d'en tenir une liste par
# système qui se périmerait avec la version.
function(transfertphoto_ffmpeg_read_system_libs out)
    set(system_libs "")
    foreach(lib IN LISTS transfertphoto_ffmpeg_libs)
        file(STRINGS "${transfertphoto_ffmpeg_prefix}/lib/pkgconfig/lib${lib}.pc" lines REGEX "^Libs(\\.private)?:")
        list(TRANSFORM lines REPLACE "^Libs(\\.private)?:" "")
        list(JOIN lines " " line)
        separate_arguments(tokens UNIX_COMMAND "${line}")
        set(framework OFF)
        foreach(token IN LISTS tokens)
            if(framework)
                list(APPEND system_libs "-framework ${token}")
                set(framework OFF)
            elseif(token STREQUAL "-framework")
                set(framework ON)
            elseif(token MATCHES "^-l(.+)$")
                # Nos propres bibliothèques y figurent aussi : déjà liées.
                # libatomic, que configure ajoute dès qu'elle existe, n'est
                # pas appelée sur x86_64 ni arm64, où les opérations atomiques
                # sont en ligne ; elle ferait une dépendance dynamique de
                # plus, le cas échéant.
                if(NOT CMAKE_MATCH_1 IN_LIST transfertphoto_ffmpeg_libs AND NOT CMAKE_MATCH_1 STREQUAL "atomic")
                    list(APPEND system_libs "${CMAKE_MATCH_1}")
                endif()
            elseif(token MATCHES "\\.lib$" OR token MATCHES "^-pthread$")
                list(APPEND system_libs "${token}")
            endif()
        endforeach()
    endforeach()
    list(REMOVE_DUPLICATES system_libs)
    set(${out} "${system_libs}" PARENT_SCOPE)
endfunction()
transfertphoto_ffmpeg_read_system_libs(transfertphoto_ffmpeg_system_libs)
message(STATUS "FFmpeg ${transfertphoto_ffmpeg_version} : ${transfertphoto_ffmpeg_prefix}, "
    "bibliothèques du système : ${transfertphoto_ffmpeg_system_libs}")

# Une cible importée par bibliothèque, dans l'ordre de l'édition de liens
# statique : chacune avant celles dont elle dépend.
add_library(transfertphoto_ffmpeg INTERFACE)
foreach(lib IN LISTS transfertphoto_ffmpeg_libs)
    add_library(transfertphoto_ffmpeg_${lib} STATIC IMPORTED)
    set_target_properties(transfertphoto_ffmpeg_${lib} PROPERTIES
        IMPORTED_LOCATION "${transfertphoto_ffmpeg_prefix}/lib/${transfertphoto_ffmpeg_libpref}${lib}${transfertphoto_ffmpeg_libsuf}")
    target_link_libraries(transfertphoto_ffmpeg INTERFACE transfertphoto_ffmpeg_${lib})
endforeach()
# En-têtes en SYSTEM, comme toute cible importée. Ils n'ont pas de garde
# extern "C" : à inclure dans un bloc extern "C".
target_include_directories(transfertphoto_ffmpeg SYSTEM INTERFACE "${transfertphoto_ffmpeg_prefix}/include")
target_link_libraries(transfertphoto_ffmpeg INTERFACE ${transfertphoto_ffmpeg_system_libs})
add_library(transfertphoto::ffmpeg ALIAS transfertphoto_ffmpeg)
