cmake_minimum_required(VERSION 3.18)
project(SegmentPuzzler LANGUAGES CXX VERSION 0.4.6)
string(TOLOWER "${PROJECT_NAME}" PROJECT_NAME_LOWER)
set(CMAKE_CXX_STANDARD 17)
set(BUILD_SHARED_LIBS ON)

message(STATUS "Building SegmentPuzzler Version ${PROJECT_VERSION}")

if (NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING
            "None Debug Release RelWithDebInfo MinSizeRel"
            FORCE)
endif ()

option(DEPLOY "Enable deployment settings" TRUE)
option(LINK_TIME_OPTIMIZATION "Enable Link Time Optimization" TRUE)
option(BUILD_TESTING "Enable testing" FALSE)
option(BUILD_BENCHMARKS "Enable benchmark executables" FALSE)
option(SEGMENT_PUZZLER_ENABLE_PERFETTO "Enable Perfetto tracing support for benchmark executables" TRUE)
option(RUN_WITH_ASAN "Enable Address Sanitizer" FALSE)
option(RUN_WITH_TSAN "Enable Thread Sanitizer" FALSE)
option(ADD_DEBUG_SYMBOL_O0 "Add debug symbols and O0" FALSE)
option(USE_OMP "Enable OpenMP" TRUE)
set(SEGMENT_PUZZLER_QT_MAJOR "6" CACHE STRING "Qt major version to build against: 5 or 6")
set_property(CACHE SEGMENT_PUZZLER_QT_MAJOR PROPERTY STRINGS 5 6)
if (NOT SEGMENT_PUZZLER_QT_MAJOR STREQUAL "5" AND
        NOT SEGMENT_PUZZLER_QT_MAJOR STREQUAL "6")
    message(FATAL_ERROR
            "SEGMENT_PUZZLER_QT_MAJOR must be 5 or 6, got '${SEGMENT_PUZZLER_QT_MAJOR}'")
endif ()
set(SEGMENT_PUZZLER_QT_PACKAGE "Qt${SEGMENT_PUZZLER_QT_MAJOR}")
set(SEGMENT_PUZZLER_PERFETTO_SDK_DIR "${CMAKE_SOURCE_DIR}/thirdparty/perfetto-cpp-sdk-src"
        CACHE PATH "Path to a Perfetto SDK directory containing perfetto.h and perfetto.cc")

if (USE_OMP)
    if (APPLE AND NOT OpenMP_ROOT)
        if (EXISTS "/opt/homebrew/opt/libomp")
            set(OpenMP_ROOT "/opt/homebrew/opt/libomp")
        elseif (EXISTS "/usr/local/opt/libomp")
            set(OpenMP_ROOT "/usr/local/opt/libomp")
        endif ()
    endif ()
    find_package(OpenMP REQUIRED COMPONENTS CXX)
endif ()


set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)
if (UNIX AND NOT APPLE)
    set(LINUX TRUE)
endif ()

MESSAGE(STATUS "CMAKE_BUILD_TYPE: " ${CMAKE_BUILD_TYPE})
MESSAGE(STATUS "DEPLOY: " ${DEPLOY})
MESSAGE(STATUS "LINK_TIME_OPTIMIZATION: " ${LINK_TIME_OPTIMIZATION})
MESSAGE(STATUS "BUILD_TESTING: " ${BUILD_TESTING})
MESSAGE(STATUS "BUILD_BENCHMARKS: " ${BUILD_BENCHMARKS})
MESSAGE(STATUS "SEGMENT_PUZZLER_ENABLE_PERFETTO: " ${SEGMENT_PUZZLER_ENABLE_PERFETTO})
MESSAGE(STATUS "SEGMENT_PUZZLER_PERFETTO_SDK_DIR: " ${SEGMENT_PUZZLER_PERFETTO_SDK_DIR})
MESSAGE(STATUS "UNIX: " ${UNIX})
MESSAGE(STATUS "LINUX: " ${LINUX})
MESSAGE(STATUS "APPLE: " ${APPLE})
MESSAGE(STATUS "MSVC: " ${MSVC})
MESSAGE(STATUS "RUN_WITH_ASAN: " ${RUN_WITH_ASAN})
MESSAGE(STATUS "RUN_WITH_TSAN: " ${RUN_WITH_TSAN})
MESSAGE(STATUS "ADD_DEBUG_SYMBOL_O0: " ${ADD_DEBUG_SYMBOL_O0})
MESSAGE(STATUS "USE_OMP: " ${USE_OMP})
MESSAGE(STATUS "SEGMENT_PUZZLER_QT_MAJOR: " ${SEGMENT_PUZZLER_QT_MAJOR})

### Apple compile options
if (APPLE AND DEPLOY)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "15" CACHE STRING "Minimum OS X deployment version" FORCE)
    set(CMAKE_INSTALL_PREFIX ${CMAKE_BINARY_DIR})
    set(CMAKE_SKIP_INSTALL_RPATH TRUE)
    set(prefix "${PROJECT_NAME}.app/Contents")
    set(INSTALL_RUNTIME_DIR "${prefix}/MacOS")
    set(INSTALL_CMAKE_DIR "${prefix}/Resources")
#    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -I/usr/local/include")

    set(ICON_COMPOSER_NAME "SegmentPuzzler")
    set(ICON_COMPOSER_FILE
            "${CMAKE_SOURCE_DIR}/resources/images/${ICON_COMPOSER_NAME}.icon")
    set(ICON_COMPOSER_INPUTS
            "${ICON_COMPOSER_FILE}/icon.json"
            "${ICON_COMPOSER_FILE}/Assets/SegmentPuzzler-heart.svg")

    set(ICON_COMPOSER_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/icon-composer")
    set(ICON_COMPOSER_ASSETS_CAR "${ICON_COMPOSER_OUTPUT_DIR}/Assets.car")
    set(ICON_COMPOSER_ICNS "${ICON_COMPOSER_OUTPUT_DIR}/${ICON_COMPOSER_NAME}.icns")
    set(ICON_COMPOSER_PARTIAL_PLIST "${ICON_COMPOSER_OUTPUT_DIR}/partial-info.plist")

    option(SEGMENT_PUZZLER_USE_ICON_COMPOSER "Compile the layered macOS app icon" ON)
    if (SEGMENT_PUZZLER_USE_ICON_COMPOSER)
        find_program(SEGMENT_PUZZLER_XCRUN_EXECUTABLE xcrun)
        if (NOT SEGMENT_PUZZLER_XCRUN_EXECUTABLE)
            message(FATAL_ERROR "Xcode 26 or newer is required to compile the app icon")
        endif ()

        add_custom_command(
            OUTPUT
            "${ICON_COMPOSER_ASSETS_CAR}"
            "${ICON_COMPOSER_ICNS}"
            "${ICON_COMPOSER_PARTIAL_PLIST}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${ICON_COMPOSER_OUTPUT_DIR}"
            COMMAND "${SEGMENT_PUZZLER_XCRUN_EXECUTABLE}" actool
            "${ICON_COMPOSER_FILE}"
            --compile "${ICON_COMPOSER_OUTPUT_DIR}"
            --output-format human-readable-text
            --notices
            --warnings
            --output-partial-info-plist "${ICON_COMPOSER_PARTIAL_PLIST}"
            --app-icon "${ICON_COMPOSER_NAME}"
            --enable-on-demand-resources NO
            --standalone-icon-behavior all
            --development-region en
            --target-device mac
            --minimum-deployment-target "${CMAKE_OSX_DEPLOYMENT_TARGET}"
            --platform macosx
            --bundle-identifier "de.joegreiner.${PROJECT_NAME_LOWER}"
            DEPENDS ${ICON_COMPOSER_INPUTS}
            COMMENT "Compiling the SegmentPuzzler Icon Composer asset"
            VERBATIM)
        set(APP_ICON_RESOURCES
            "${ICON_COMPOSER_ASSETS_CAR}"
            "${ICON_COMPOSER_ICNS}")
        set(MACOSX_BUNDLE_ICON_NAME_ENTRY
            "<key>CFBundleIconName</key>\n    <string>${ICON_COMPOSER_NAME}</string>")
        message(STATUS "Using Icon Composer asset: ${ICON_COMPOSER_FILE}")
    else ()
        set(MACOS_ICON_PNG "${CMAKE_SOURCE_DIR}/resources/images/icon.png")
        add_custom_command(
            OUTPUT "${ICON_COMPOSER_ICNS}"
            COMMAND "${CMAKE_COMMAND}"
                "-DICON_PNG=${MACOS_ICON_PNG}"
                "-DOUTPUT_ICNS=${ICON_COMPOSER_ICNS}"
                -P "${CMAKE_SOURCE_DIR}/cmake/GenerateMacIcon.cmake"
            DEPENDS "${MACOS_ICON_PNG}" "${CMAKE_SOURCE_DIR}/cmake/GenerateMacIcon.cmake"
            COMMENT "Generating the macOS app icon from PNG"
            VERBATIM)
        set(APP_ICON_RESOURCES "${ICON_COMPOSER_ICNS}")
        set(MACOSX_BUNDLE_ICON_NAME_ENTRY "")
        message(STATUS "Using static macOS icon: ${MACOS_ICON_PNG}")
    endif ()

    set(MACOSX_BUNDLE_ICON_FILE "${ICON_COMPOSER_NAME}")
    set_source_files_properties(${APP_ICON_RESOURCES}
            PROPERTIES
            GENERATED TRUE
            MACOSX_PACKAGE_LOCATION "Resources")
endif ()

set(SEGMENT_PUZZLER_PERFETTO_AVAILABLE FALSE)

if (BUILD_BENCHMARKS AND SEGMENT_PUZZLER_ENABLE_PERFETTO)
    if (EXISTS "${SEGMENT_PUZZLER_PERFETTO_SDK_DIR}/perfetto.h" AND
            EXISTS "${SEGMENT_PUZZLER_PERFETTO_SDK_DIR}/perfetto.cc")
        set(SEGMENT_PUZZLER_PERFETTO_AVAILABLE TRUE)
        find_package(Threads REQUIRED)

        add_library(segmentpuzzler_perfetto_sdk STATIC
                "${SEGMENT_PUZZLER_PERFETTO_SDK_DIR}/perfetto.cc")
        target_include_directories(segmentpuzzler_perfetto_sdk PUBLIC
                "${SEGMENT_PUZZLER_PERFETTO_SDK_DIR}")
        target_link_libraries(segmentpuzzler_perfetto_sdk PUBLIC Threads::Threads)

        if (WIN32)
            target_compile_options(segmentpuzzler_perfetto_sdk PRIVATE /bigobj)
            target_compile_definitions(segmentpuzzler_perfetto_sdk PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX)
        endif ()

        message(STATUS "Perfetto SDK enabled from ${SEGMENT_PUZZLER_PERFETTO_SDK_DIR}")
    else ()
        message(STATUS
                "Perfetto SDK not found at ${SEGMENT_PUZZLER_PERFETTO_SDK_DIR}. "
                "Run scripts/setup_perfetto_sdk.sh or set -DSEGMENT_PUZZLER_PERFETTO_SDK_DIR=<path>.")
    endif ()
endif ()

### MSVC compile options
if (MSVC)
    MESSAGE(STATUS "Using MSVC")
    add_compile_options("$<$<CONFIG:Release>:/Ox>")
    add_compile_options(/F 8388608)
endif ()

### Unix compile options
if (UNIX)
    add_compile_options("$<$<CONFIG:Debug>:-O2>" "$<$<CONFIG:Debug>:-g3>")
endif ()

if (RUN_WITH_ASAN)
    add_compile_options(-fsanitize=address -fno-omit-frame-pointer -g -O1)
    string(APPEND CMAKE_EXE_LINKER_FLAGS " -fsanitize=address")
    MESSAGE(STATUS "Running with Address Sanitizer")
endif ()

if (RUN_WITH_TSAN)
    add_compile_options(-fsanitize=thread -fno-omit-frame-pointer -g -O1)
    string(APPEND CMAKE_EXE_LINKER_FLAGS " -fsanitize=thread")
    MESSAGE(STATUS "Running with Thread Sanitizer")
endif ()

if (ADD_DEBUG_SYMBOL_O0)
    add_compile_options(-g -O0)
    MESSAGE(STATUS "Adding debug symbols and O0")
endif ()

find_package(${SEGMENT_PUZZLER_QT_PACKAGE} REQUIRED COMPONENTS Core Gui Widgets Network Concurrent)
set(SEGMENT_PUZZLER_QT_CORE_LIBRARY ${SEGMENT_PUZZLER_QT_PACKAGE}::Core)
set(SEGMENT_PUZZLER_QT_WIDGET_LIBRARIES
        ${SEGMENT_PUZZLER_QT_PACKAGE}::Widgets
        ${SEGMENT_PUZZLER_QT_PACKAGE}::Concurrent)
set(SEGMENT_PUZZLER_QT_WIDGET_NETWORK_LIBRARIES
        ${SEGMENT_PUZZLER_QT_WIDGET_LIBRARIES}
        ${SEGMENT_PUZZLER_QT_PACKAGE}::Network)

find_package(ITK 6 QUIET)
if (NOT ITK_FOUND)
    set(ITK_DIR "" CACHE PATH "Path to ITK 6, e.g. /usr/local/lib/cmake/ITK-6.0")
    message(FATAL_ERROR "ITK 6 was not found. Please provide the path to ITKConfig.cmake with -DITK_DIR=<path>, e.g.\n"
            "Linux: cmake -DITK_DIR=/usr/local/lib/cmake/ITK-6.0 build/\n"
            "Windows: cmake -DITK_DIR=C:/ITK/lib/cmake/ITK-6.0 build/\n"
            "Mac: cmake -DITK_DIR=/usr/local/lib/cmake/ITK-6.0 build/")
endif ()
itk_generate_factory_registration(ImageIO)
set(SEGMENT_PUZZLER_ITK_LIBRARIES
        ${ITK_INTERFACE_LIBRARIES}
        ITK::ITKImageIO)

if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
include(cmake/ZlibNg.cmake)
FetchContent_Declare(xxhash
    URL https://codeload.github.com/Cyan4973/xxHash/tar.gz/refs/tags/v0.8.3
    URL_HASH SHA256=aae608dfe8213dfd05d909a57718ef82f30722c392344583d3f39050c7f29a80)
FetchContent_MakeAvailable(xxhash)

add_library(segmentpuzzler_volume_io STATIC src/viewers/VolumeRegionIO.cpp src/utils/AppLogger.cpp)
set_target_properties(segmentpuzzler_volume_io PROPERTIES
        AUTOMOC OFF AUTOUIC OFF AUTORCC OFF POSITION_INDEPENDENT_CODE ON)
target_include_directories(segmentpuzzler_volume_io PUBLIC ${CMAKE_SOURCE_DIR} PRIVATE "${xxhash_SOURCE_DIR}")
target_link_libraries(segmentpuzzler_volume_io PUBLIC ${SEGMENT_PUZZLER_ITK_LIBRARIES}
        ${SEGMENT_PUZZLER_QT_CORE_LIBRARY}
        PRIVATE zlib-ng::zlib)
list(APPEND SEGMENT_PUZZLER_ITK_LIBRARIES segmentpuzzler_volume_io)

add_library(segmentpuzzler_worker_threads STATIC src/utils/WorkerThreads.cpp)
set_target_properties(segmentpuzzler_worker_threads PROPERTIES
        AUTOMOC OFF AUTOUIC OFF AUTORCC OFF POSITION_INDEPENDENT_CODE ON)
target_include_directories(segmentpuzzler_worker_threads PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(segmentpuzzler_worker_threads PRIVATE ITK::itksys)
target_link_libraries(segmentpuzzler_volume_io PUBLIC segmentpuzzler_worker_threads)
if (USE_OMP)
    target_compile_definitions(segmentpuzzler_worker_threads PRIVATE USE_OMP)
    target_compile_definitions(segmentpuzzler_volume_io PUBLIC USE_OMP)
    target_link_libraries(segmentpuzzler_volume_io PUBLIC OpenMP::OpenMP_CXX)
endif ()

find_package(VTK 9.7 REQUIRED COMPONENTS
        CommonCore CommonDataModel
        FiltersCore FiltersGeneral FiltersSources
        ImagingCore ImagingGeneral
        RenderingCore RenderingOpenGL2 RenderingAnnotation
        InteractionStyle InteractionWidgets
        GUISupportQt)
set(SEGMENT_PUZZLER_VTK_QT_MAJOR "")
if (DEFINED VTK_QT_VERSION AND NOT "${VTK_QT_VERSION}" STREQUAL "")
    set(SEGMENT_PUZZLER_VTK_QT_MAJOR "${VTK_QT_VERSION}")
elseif (TARGET VTK::GUISupportQt)
    get_target_property(SEGMENT_PUZZLER_VTK_QT_LINKS
            VTK::GUISupportQt
            INTERFACE_LINK_LIBRARIES)
    foreach(SEGMENT_PUZZLER_VTK_QT_LINK IN LISTS SEGMENT_PUZZLER_VTK_QT_LINKS)
        if (SEGMENT_PUZZLER_VTK_QT_LINK MATCHES "^Qt([56])::")
            set(SEGMENT_PUZZLER_VTK_QT_MAJOR "${CMAKE_MATCH_1}")
        endif ()
    endforeach()
endif ()
if (SEGMENT_PUZZLER_VTK_QT_MAJOR STREQUAL "")
    set(SEGMENT_PUZZLER_VTK_QT_MAJOR "<unknown>")
endif ()
if (NOT SEGMENT_PUZZLER_VTK_QT_MAJOR STREQUAL SEGMENT_PUZZLER_QT_MAJOR)
    message(FATAL_ERROR
            "SegmentPuzzler is configured for Qt${SEGMENT_PUZZLER_QT_MAJOR}, "
            "but VTK reports Qt${SEGMENT_PUZZLER_VTK_QT_MAJOR}. "
            "Use a VTK_DIR built with the same Qt major. Current VTK_DIR='${VTK_DIR}'.")
endif ()
MESSAGE(STATUS "VTK_DIR: " ${VTK_DIR})
MESSAGE(STATUS "VTK_QT_VERSION: " ${SEGMENT_PUZZLER_VTK_QT_MAJOR})

if (MSVC) # not needed for Mac
    find_package(OpenSSL QUIET)
    if (NOT OpenSSL_FOUND)
        # look for ssl installation in qt, can be installed with build tools -> openssl -> binaries
#            set(OPENSSL_ROOT_DIR "${${SEGMENT_PUZZLER_QT_PACKAGE}_DIR}/../../../../../Tools/OpenSSLv3/Win_x64")
#            set(OPENSSL_INCLUDE_DIR "${OPENSSL_ROOT_DIR}/include")
#            set(OPENSSL_BIN_DIR "${OPENSSL_ROOT_DIR}/bin")
#            set(OPENSSL_LIBRARIES "${OPENSSL_ROOT_DIR}/lib/libssl.lib;${OPENSSL_ROOT_DIR}/lib/libcrypto.lib")


            # for https://slproweb.com/download/Win32OpenSSL-1_1_1w.exe installer
            set(OPENSSL_ROOT_DIR "C:/Program Files (x86)/OpenSSL-Win32")
            set(OPENSSL_INCLUDE_DIR "${OPENSSL_ROOT_DIR}/include")
            set(OPENSSL_LIBRARIES "${OPENSSL_ROOT_DIR}/lib/libssl.lib;${OPENSSL_ROOT_DIR}/lib/libcrypto.lib")
            set(OPENSSL_BIN_DIR "${OPENSSL_ROOT_DIR}/bin")

            message(STATUS "  Includes Guess: ${OPENSSL_INCLUDE_DIR}")
            message(STATUS "  Libraries Guess: ${OPENSSL_LIBRARIES}")
            message(STATUS "  Binaries Guess: ${OPENSSL_BIN_DIR}")


        # Locate OpenSSL again
        find_package(OpenSSL)

        if (NOT OpenSSL_FOUND)
            message(STATUS "OpenSSL not found! SSL/TLS support is required for downloading sample files")
        else()
            message(STATUS "OpenSSL found:")
            message(STATUS "  Includes: ${OPENSSL_INCLUDE_DIR}")
            message(STATUS "  Libraries: ${OPENSSL_LIBRARIES}")
            message(STATUS "  Binaries: ${OPENSSL_BIN_DIR}")
        endif ()
    endif ()
endif()


MESSAGE(STATUS "${SEGMENT_PUZZLER_QT_PACKAGE}_DIR: " ${${SEGMENT_PUZZLER_QT_PACKAGE}_DIR})
MESSAGE(STATUS "SEGMENT_PUZZLER_ITK_LIBRARIES: " ${SEGMENT_PUZZLER_ITK_LIBRARIES})
MESSAGE(STATUS "${SEGMENT_PUZZLER_QT_PACKAGE}Widgets_INCLUDE_DIRS:" ${${SEGMENT_PUZZLER_QT_PACKAGE}Widgets_INCLUDE_DIRS})



# print compile options
MESSAGE(STATUS "CMAKE_CXX_FLAGS: " ${CMAKE_CXX_FLAGS})
MESSAGE(STATUS "CMAKE_CXX_FLAGS_RELEASE: " ${CMAKE_CXX_FLAGS_RELEASE})
MESSAGE(STATUS "CMAKE_CXX_FLAGS_DEBUG: " ${CMAKE_CXX_FLAGS_DEBUG})
MESSAGE(STATUS "CMAKE_CXX_FLAGS_RELWITHDEBINFO: " ${CMAKE_CXX_FLAGS_RELWITHDEBINFO})
MESSAGE(STATUS "CMAKE_CXX_FLAGS_MINSIZEREL: " ${CMAKE_CXX_FLAGS_MINSIZEREL})


# the order of src file matters! forward declarations!
file(GLOB_RECURSE SRCS
        "src/qtUtils/*.cpp"
        "src/controllers/*.cpp"
        )
# These dialogs are only used by the application.
list(REMOVE_ITEM SRCS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/qtUtils/AboutDialog.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/qtUtils/GraphicsSettings.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/qtUtils/CitationDialog.cpp")

set(SRC_VIEWERS
        src/viewers/fileIO.cpp
        src/viewers/itkSignal.cpp
        src/viewers/SliceViewerITKSignal.cpp
        src/viewers/SliceViewer.cpp
        src/viewers/AnnotationSliceViewer.cpp
        src/viewers/OrthoViewer.cpp
        src/viewers/Segment3DViewerDialog.cpp
        src/viewers/SegmentMeshBatchRenderer.cpp
        )

set(SRC_RAG_MERGING_CORE
        src/utils/RegionAdjacencyGraph.cpp
        src/utils/RegionMerger.cpp
        )

set(SRC_RAG_AGGLOMERATION
        ${SRC_RAG_MERGING_CORE}
        src/utils/WatershedRagAgglomeration.cpp
        )

set(SRC_UTILS
        src/utils/roi.cpp
        src/utils/voxel.cpp
        src/utils/utils.cpp
        src/utils/PCA.cxx
        src/utils/systemStats.cpp
        src/utils/FastMarkerWatershed3D.cpp
        src/utils/BlockwiseFastMarkerWatershed3D.cpp
        src/utils/DistanceMapFH3D.cpp
        src/utils/DistanceMapSeedExtractors.cpp
        src/utils/ConnectedComponentLabelSplitter.cpp
        src/utils/DistanceMapCliIO.cpp
        ${SRC_RAG_AGGLOMERATION}
        )

set(SRC_ITKIMAGEFILTERS
        src/itkImageFilters/itkWatershedHelpers.cpp
        )

set(SRC_WATERSHED_HELPER_DEPS
        src/itkImageFilters/itkWatershedHelpers.cpp
        src/utils/FastMarkerWatershed3D.cpp
        src/utils/BlockwiseFastMarkerWatershed3D.cpp
        src/utils/DistanceMapFH3D.cpp
        src/utils/DistanceMapSeedExtractors.cpp
        )

set(SRC_SEGMENTHANDLERS
        src/segment_handling/Graph.cpp
        src/segment_handling/Projected3DCut.cpp
        src/segment_handling/SeededWatershedSplit.cpp
        src/segment_handling/graphBase.cpp
        src/segment_handling/oneSidedInitialEdge.cpp
        src/segment_handling/twoSidedInitialEdge.cpp
        src/segment_handling/baseEdge.cpp
        src/segment_handling/workingEdge.cpp
        src/segment_handling/baseNode.cpp
        src/segment_handling/initialNode.cpp
        src/segment_handling/workingNode.cpp
        src/segment_handling/feature.cpp
        src/segment_handling/SegmentManager.cpp
        )

set(QT_RESOURCES
        resources/icon.qrc
        resources/citation.qrc
        qdarkstyle/dark/style.qrc
        )
set(SRC_NOTES
        src/notes/NoteStore.cpp
        src/notes/NoteListDialog.cpp
        )
set(SRC_CORRECT_ORDER ${SRC_UTILS} ${SRC_ITKIMAGEFILTERS} ${SRC_SEGMENTHANDLERS} ${SRC_NOTES} ${SRC_VIEWERS} ${SRCS} ${QT_RESOURCES})
if (WIN32)
    list(APPEND SRC_CORRECT_ORDER resources/SegmentPuzzler.rc)
endif()




if (APPLE)
    MESSAGE(STATUS "Using Bundle for MacOS")
    add_executable(SegmentPuzzler MACOSX_BUNDLE main.cpp src/utils/StartupVolumes.cpp src/mainWindow.cpp ${SRC_CORRECT_ORDER} ${APP_ICON_RESOURCES})
    set_target_properties(SegmentPuzzler PROPERTIES
            MACOSX_BUNDLE_ICON_FILE ${MACOSX_BUNDLE_ICON_FILE}
            MACOSX_BUNDLE_INFO_PLIST ${CMAKE_SOURCE_DIR}/resources/Info.plist.in
            RESOURCE "${APP_ICON_RESOURCES}"
            )
else ()
    add_executable(SegmentPuzzler main.cpp src/utils/StartupVolumes.cpp src/mainWindow.cpp ${SRC_CORRECT_ORDER})
endif ()

add_custom_target(segmentpuzzler_build_info
        COMMAND "${CMAKE_COMMAND}"
        "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
        "-DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/generated/SegmentPuzzlerBuildInfo.h"
        "-DAPP_VERSION=${PROJECT_VERSION}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/GenerateBuildInfo.cmake"
        BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/generated/SegmentPuzzlerBuildInfo.h"
        VERBATIM)
add_dependencies(SegmentPuzzler segmentpuzzler_build_info)
target_include_directories(SegmentPuzzler PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_sources(SegmentPuzzler PRIVATE src/qtUtils/AboutDialog.cpp src/qtUtils/CitationDialog.cpp
        src/qtUtils/GraphicsSettings.cpp)

add_subdirectory(src/image_storage)
target_link_libraries(segmentpuzzler_volume_io PUBLIC segmentpuzzler_image_storage)
list(APPEND SEGMENT_PUZZLER_ITK_LIBRARIES segmentpuzzler_image_storage)
target_link_libraries(SegmentPuzzler segmentpuzzler_image_storage segmentpuzzler_worker_threads ${SEGMENT_PUZZLER_ITK_LIBRARIES} ${SEGMENT_PUZZLER_QT_WIDGET_NETWORK_LIBRARIES} ${HDF5_CXX_LIBRARIES} ${HDF5_LIBRARIES} ${VTK_LIBRARIES})
if (USE_OMP)
    target_compile_definitions(SegmentPuzzler PRIVATE USE_OMP)
    target_link_libraries(SegmentPuzzler OpenMP::OpenMP_CXX)
endif ()

if (LINK_TIME_OPTIMIZATION)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT SEGMENT_PUZZLER_IPO_SUPPORTED
            OUTPUT SEGMENT_PUZZLER_IPO_ERROR
            LANGUAGES CXX)
    if (SEGMENT_PUZZLER_IPO_SUPPORTED)
        set_property(TARGET SegmentPuzzler PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
        set_property(TARGET SegmentPuzzler PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO TRUE)
        message(STATUS "IPO/LTO enabled for SegmentPuzzler Release builds")
    else()
        message(WARNING "IPO/LTO requested but not supported: ${SEGMENT_PUZZLER_IPO_ERROR}")
    endif()
endif()

vtk_module_autoinit(TARGETS SegmentPuzzler MODULES ${VTK_LIBRARIES})

if (MSVC)
    if (CMAKE_VERSION VERSION_GREATER_EQUAL 3.21)
        add_custom_command(TARGET SegmentPuzzler POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    $<TARGET_RUNTIME_DLLS:SegmentPuzzler>
                    $<TARGET_FILE_DIR:SegmentPuzzler>
            COMMAND_EXPAND_LISTS
            VERBATIM)
    else()
        message(WARNING
                "Automatic runtime DLL copy requires CMake 3.21 or newer. "
                "Add VTK, ITK, HDF5, Qt, and OpenMP DLL directories to PATH "
                "before running SegmentPuzzler from the build tree.")
    endif()

    file(GLOB OPENSSL_DLLS "${OPENSSL_BIN_DIR}/*.dll")
    if (OPENSSL_DLLS)
        message(STATUS "Copying OpenSSL DLLs from ${OPENSSL_BIN_DIR} to target directory.")
        foreach(DLL ${OPENSSL_DLLS})
            add_custom_command(TARGET SegmentPuzzler POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${DLL} $<TARGET_FILE_DIR:SegmentPuzzler>)
        endforeach()
    else()
        message(WARNING "No OpenSSL DLLs found in ${OPENSSL_BIN_DIR}. Ensure OpenSSL is installed and the path is correct.")
    endif()
endif()


# copy the sample data to the build directory
# now done on the fly in the code
#set(SAMPLE_SEGMENTATION_FILE "sampleData/Stack.nrrd")
#configure_file(${CMAKE_CURRENT_SOURCE_DIR}/${SAMPLE_SEGMENTATION_FILE} ${CMAKE_CURRENT_BINARY_DIR}/${SAMPLE_SEGMENTATION_FILE} COPYONLY)

if (BUILD_TESTING)
    enable_testing()

    add_executable(test_GraphicsSettings examples/viewers/test_graphics_settings.cpp
            src/qtUtils/GraphicsSettings.cpp src/utils/AppLogger.cpp)
    target_include_directories(test_GraphicsSettings PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(test_GraphicsSettings PRIVATE ${SEGMENT_PUZZLER_QT_WIDGET_LIBRARIES} ${VTK_LIBRARIES})
    vtk_module_autoinit(TARGETS test_GraphicsSettings MODULES ${VTK_LIBRARIES})
    add_test(NAME GraphicsSettings COMMAND test_GraphicsSettings)
    set_tests_properties(GraphicsSettings PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 45)
    if (UNIX)
        add_test(NAME GraphicsAppRun COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/scripts/linux/test-apprun.sh)
        set_tests_properties(GraphicsAppRun PROPERTIES TIMEOUT 15)
    endif ()

    add_executable(test_VolumeRegionIO examples/viewers/test_volume_region_io.cpp)
    set_target_properties(test_VolumeRegionIO PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    target_link_libraries(test_VolumeRegionIO PRIVATE segmentpuzzler_volume_io)
    add_test(NAME VolumeRegionIO COMMAND test_VolumeRegionIO)

    add_executable(test_NoteStore examples/viewers/test_note_store.cpp src/notes/NoteStore.cpp)
    target_include_directories(test_NoteStore PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(test_NoteStore PRIVATE ${SEGMENT_PUZZLER_QT_CORE_LIBRARY})
    add_test(NAME NoteStore COMMAND test_NoteStore)

    add_executable(test_NoteListDialog examples/viewers/test_note_list_dialog.cpp
            src/notes/NoteStore.cpp src/notes/NoteListDialog.cpp)
    target_include_directories(test_NoteListDialog PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(test_NoteListDialog PRIVATE ${SEGMENT_PUZZLER_QT_WIDGET_LIBRARIES})
    add_test(NAME NoteListDialog COMMAND test_NoteListDialog)
    set_tests_properties(NoteListDialog PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)

    add_executable(test_VolumeFileDialog examples/viewers/test_volume_file_dialog.cpp
            src/qtUtils/VolumeFileDialog.cpp src/qtUtils/QImageSelectionRadioButtons.cpp)
    target_link_libraries(test_VolumeFileDialog PRIVATE segmentpuzzler_volume_io ${SEGMENT_PUZZLER_QT_WIDGET_NETWORK_LIBRARIES})
    add_test(NAME VolumeFileDialog COMMAND test_VolumeFileDialog)
    set_tests_properties(VolumeFileDialog PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)

    add_executable(test_VolumeLoading examples/viewers/test_volume_loading.cpp src/utils/StartupVolumes.cpp ${SRC_CORRECT_ORDER})
    target_link_libraries(test_VolumeLoading segmentpuzzler_worker_threads ${SEGMENT_PUZZLER_ITK_LIBRARIES}
            ${SEGMENT_PUZZLER_QT_WIDGET_LIBRARIES} ${HDF5_CXX_LIBRARIES} ${HDF5_LIBRARIES} ${VTK_LIBRARIES})
    vtk_module_autoinit(TARGETS test_VolumeLoading MODULES ${VTK_LIBRARIES})
    if (USE_OMP)
        target_compile_definitions(test_VolumeLoading PRIVATE USE_OMP)
        target_link_libraries(test_VolumeLoading OpenMP::OpenMP_CXX)
    endif ()
    add_test(NAME VolumeLoading COMMAND test_VolumeLoading)
    set_tests_properties(VolumeLoading PROPERTIES TIMEOUT 60)

    add_executable(test_SegmentTable examples/viewers/test_segment_table.cpp ${SRC_CORRECT_ORDER})
    target_link_libraries(test_SegmentTable segmentpuzzler_worker_threads ${SEGMENT_PUZZLER_ITK_LIBRARIES}
            ${SEGMENT_PUZZLER_QT_WIDGET_LIBRARIES} ${HDF5_CXX_LIBRARIES} ${HDF5_LIBRARIES} ${VTK_LIBRARIES})
    vtk_module_autoinit(TARGETS test_SegmentTable MODULES ${VTK_LIBRARIES})
    if (USE_OMP)
        target_compile_definitions(test_SegmentTable PRIVATE USE_OMP)
        target_link_libraries(test_SegmentTable OpenMP::OpenMP_CXX)
    endif ()
    add_test(NAME SegmentTable COMMAND test_SegmentTable)
    set_tests_properties(SegmentTable PROPERTIES TIMEOUT 60)

    add_executable(test_LabelScan examples/viewers/test_label_scan.cpp)
    set_target_properties(test_LabelScan PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    target_link_libraries(test_LabelScan PRIVATE segmentpuzzler_worker_threads)
    if (USE_OMP)
        target_compile_definitions(test_LabelScan PRIVATE USE_OMP)
        target_link_libraries(test_LabelScan PRIVATE OpenMP::OpenMP_CXX)
    endif ()
    add_test(NAME LabelScan COMMAND test_LabelScan)

    add_executable(test_WorkerThreads
            examples/benchmarks/test_worker_threads.cpp
            src/utils/DistanceMapFH3D.cpp
            ${SRC_RAG_AGGLOMERATION})
    set_target_properties(test_WorkerThreads PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    target_link_libraries(test_WorkerThreads segmentpuzzler_worker_threads ${SEGMENT_PUZZLER_ITK_LIBRARIES})
    if (USE_OMP)
        target_compile_definitions(test_WorkerThreads PRIVATE USE_OMP)
        target_link_libraries(test_WorkerThreads OpenMP::OpenMP_CXX)
    endif ()

    add_executable(test_SeededWatershedSplit
            examples/viewers/test_seeded_watershed_split.cpp
            src/segment_handling/SeededWatershedSplit.cpp
            src/utils/FastMarkerWatershed3D.cpp
            src/utils/ConnectedComponentLabelSplitter.cpp
            src/utils/roi.cpp
            src/utils/voxel.cpp)
    add_executable(profile_SliceViewer examples/viewers/profile_sliceviewer.cpp ${SRC_CORRECT_ORDER})
    add_executable(profile_Projected3DCut examples/viewers/profile_projected_3d_cut.cpp ${SRC_CORRECT_ORDER})
    add_executable(test_Projected3DCut examples/viewers/test_projected_3d_cut.cpp ${SRC_CORRECT_ORDER})
    # Run directly with a native display: this exercises the first VTK frame.
    add_executable(test_SeededSplitSmoothing examples/viewers/test_seeded_split_smoothing.cpp ${SRC_CORRECT_ORDER})
    add_executable(test_3DRenderLogging examples/viewers/test_3d_render_logging.cpp ${SRC_CORRECT_ORDER})
    add_executable(test_SliceViewer examples/viewers/example_sliceviewer.cpp ${SRC_CORRECT_ORDER})
    add_executable(test_ITKSignalColorLookup
            examples/viewers/test_itk_signal_color_lookup.cpp
            src/viewers/SliceViewerITKSignal.cpp
            src/utils/AppLogger.cpp)
    add_executable(test_SelectedSegmentationAutosave
            examples/viewers/test_selected_segmentation_autosave.cpp
            src/qtUtils/SelectedSegmentationAutosave.cpp
            src/qtUtils/TaskRunner.cpp
            src/utils/AppLogger.cpp)
    add_executable(test_OrthoViewer examples/viewers/example_orthoviewer.cpp ${SRC_CORRECT_ORDER})
    add_executable(test_OrthoViewerZoom examples/viewers/test_ortho_viewer_zoom.cpp ${SRC_CORRECT_ORDER})
    add_executable(test_ConnectedComponentSplit examples/viewers/test_connected_component_split.cpp ${SRC_CORRECT_ORDER})
    add_executable(test_NonOverlappingTransfer examples/viewers/test_non_overlapping_transfer.cpp ${SRC_CORRECT_ORDER})
    add_executable(test_ParallelInitialEdges examples/viewers/test_parallel_initial_edges.cpp ${SRC_CORRECT_ORDER})
    add_executable(test_SliceViewerCoordinateMapping
            examples/viewers/test_slice_viewer_coordinate_mapping.cpp)
    add_executable(test_SliceViewerZoomPolicy
            examples/viewers/test_slice_viewer_zoom_policy.cpp)
#    add_executable(test_customwatershed examples/viewers/example_orthoviewer.cpp ${SRC_CORRECT_ORDER})
#    add_executable(test_watershed examples/viewers/example_watershed.cpp ${SRC_CORRECT_ORDER})
#    add_executable(test_watershedControl examples/viewers/example_watershedControl.cpp ${SRC_CORRECT_ORDER})
    add_executable(test_WatershedPipeline
            examples/viewers/test_watershed_pipeline.cpp
            ${SRC_CORRECT_ORDER})
    add_executable(test_FastMarkerReference
            examples/benchmarks/test_fast_marker_reference.cpp
            ${SRC_WATERSHED_HELPER_DEPS}
            src/utils/DistanceMapCliIO.cpp)
    add_executable(test_BlockwiseFastMarker
            examples/benchmarks/test_blockwise_fast_marker.cpp
            src/utils/FastMarkerWatershed3D.cpp
            src/utils/BlockwiseFastMarkerWatershed3D.cpp)
    add_executable(test_BoundaryComponentRelabel
            examples/benchmarks/test_boundary_component_relabel.cpp
            ${SRC_WATERSHED_HELPER_DEPS})
    add_executable(test_RagRegionMerger
            examples/benchmarks/test_rag_region_merger.cpp
            ${SRC_RAG_MERGING_CORE})
    target_include_directories(test_SeededWatershedSplit PRIVATE ${CMAKE_SOURCE_DIR})
    set_target_properties(test_SeededWatershedSplit PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    target_link_libraries(test_SeededWatershedSplit segmentpuzzler_worker_threads ${SEGMENT_PUZZLER_ITK_LIBRARIES})
    target_link_libraries(profile_SliceViewer segmentpuzzler_worker_threads ${SEGMENT_PUZZLER_ITK_LIBRARIES} ${SEGMENT_PUZZLER_QT_WIDGET_LIBRARIES} ${HDF5_CXX_LIBRARIES} ${HDF5_LIBRARIES} ${VTK_LIBRARIES})
    target_link_libraries(profile_Projected3DCut segmentpuzzler_worker_threads ${SEGMENT_PUZZLER_ITK_LIBRARIES} ${SEGMENT_PUZZLER_QT_WIDGET_LIBRARIES} ${HDF5_CXX_LIBRARIES} ${HDF5_LIBRARIES} ${VTK_LIBRARIES})
    target_link_libraries(test_Projected3DCut segmentpuzzler_worker_threads ${SEGMENT_PUZZLER_ITK_LIBRARIES} ${SEGMENT_PUZZLER_QT_WIDGET_LIBRARIES} ${HDF5_CXX_LIBRARIES} ${HDF5_LIBRARIES} ${VTK_LIBRARIES})
    target_link_libraries(test_SeededSplitSmoothing segmentpuzzler_worker_threads ${SEGMENT_PUZZLER_ITK_LIBRARIES} ${SEGMENT_PUZZLER_QT_WIDGET_LIBRARIES} ${HDF5_CXX_LIBRARIES} ${HDF5_LIBRARIES} ${VTK_LIBRARIES})
    target_link_libraries(test_3DRenderLogging segmentpuzzler_worker_threads ${SEGMENT_PUZZLER_ITK_LIBRARIES} ${SEGMENT_PUZZLER_QT_WIDGET_LIBRARIES} ${HDF5_CXX_LIBRARIES} ${HDF5_LIBRARIES} ${VTK_LIBRARIES})
    target_link_libraries(test_SliceViewer segmentpuzzler_worker_threads ${SEGMENT_PUZZLER_ITK_LIBRARIES} ${SEGMENT_PUZZLER_QT_WIDGET_LIBRARIES} ${HDF5_CXX_LIBRARIES} ${HDF5_LIBRARIES} ${VTK_LIBRARIES})
    target_include_directories(test_ITKSignalColorLookup PRIVATE ${CMAKE_SOURCE_DIR})
    set_target_properties(test_ITKSignalColorLookup PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    target_link_libraries(test_ITKSignalColorLookup
            segmentpuzzler_worker_threads
            ${SEGMENT_PUZZLER_ITK_LIBRARIES}
            ${SEGMENT_PUZZLER_QT_WIDGET_LIBRARIES})
    target_include_directories(test_SelectedSegmentationAutosave PRIVATE ${CMAKE_SOURCE_DIR})
    target_link_libraries(test_SelectedSegmentationAutosave
            segmentpuzzler_worker_threads
            ${SEGMENT_PUZZLER_ITK_LIBRARIES}
            ${SEGMENT_PUZZLER_QT_WIDGET_LIBRARIES})
    target_link_libraries(test_OrthoViewer segmentpuzzler_worker_threads ${SEGMENT_PUZZLER_ITK_LIBRARIES} ${SEGMENT_PUZZLER_QT_WIDGET_LIBRARIES} ${HDF5_CXX_LIBRARIES} ${HDF5_LIBRARIES} ${VTK_LIBRARIES})
    target_link_libraries(test_OrthoViewerZoom segmentpuzzler_worker_threads ${SEGMENT_PUZZLER_ITK_LIBRARIES} ${SEGMENT_PUZZLER_QT_WIDGET_LIBRARIES} ${HDF5_CXX_LIBRARIES} ${HDF5_LIBRARIES} ${VTK_LIBRARIES})
    target_link_libraries(test_ConnectedComponentSplit segmentpuzzler_worker_threads ${SEGMENT_PUZZLER_ITK_LIBRARIES} ${SEGMENT_PUZZLER_QT_WIDGET_LIBRARIES} ${HDF5_CXX_LIBRARIES} ${HDF5_LIBRARIES} ${VTK_LIBRARIES})
    target_link_libraries(test_NonOverlappingTransfer segmentpuzzler_worker_threads ${SEGMENT_PUZZLER_ITK_LIBRARIES} ${SEGMENT_PUZZLER_QT_WIDGET_LIBRARIES} ${HDF5_CXX_LIBRARIES} ${HDF5_LIBRARIES} ${VTK_LIBRARIES})
    target_link_libraries(test_ParallelInitialEdges segmentpuzzler_worker_threads ${SEGMENT_PUZZLER_ITK_LIBRARIES} ${SEGMENT_PUZZLER_QT_WIDGET_LIBRARIES} ${HDF5_CXX_LIBRARIES} ${HDF5_LIBRARIES} ${VTK_LIBRARIES})
    target_link_libraries(test_WatershedPipeline segmentpuzzler_worker_threads ${SEGMENT_PUZZLER_ITK_LIBRARIES} ${SEGMENT_PUZZLER_QT_WIDGET_NETWORK_LIBRARIES} ${HDF5_CXX_LIBRARIES} ${HDF5_LIBRARIES} ${VTK_LIBRARIES})
    target_link_libraries(test_FastMarkerReference segmentpuzzler_worker_threads ${SEGMENT_PUZZLER_ITK_LIBRARIES} ${SEGMENT_PUZZLER_QT_CORE_LIBRARY} ${SEGMENT_PUZZLER_QT_PACKAGE}::Network)
    target_include_directories(test_BlockwiseFastMarker PRIVATE ${CMAKE_SOURCE_DIR})
    set_target_properties(test_BlockwiseFastMarker PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    target_link_libraries(test_BlockwiseFastMarker segmentpuzzler_worker_threads ${SEGMENT_PUZZLER_ITK_LIBRARIES})
    target_include_directories(test_BoundaryComponentRelabel PRIVATE ${CMAKE_SOURCE_DIR})
    set_target_properties(test_BoundaryComponentRelabel PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    target_link_libraries(test_BoundaryComponentRelabel segmentpuzzler_worker_threads ${SEGMENT_PUZZLER_ITK_LIBRARIES})
    target_include_directories(test_RagRegionMerger PRIVATE ${CMAKE_SOURCE_DIR})
    set_target_properties(test_RagRegionMerger PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    target_link_libraries(test_RagRegionMerger segmentpuzzler_worker_threads ${SEGMENT_PUZZLER_ITK_LIBRARIES})
    vtk_module_autoinit(TARGETS profile_SliceViewer MODULES ${VTK_LIBRARIES})
    vtk_module_autoinit(TARGETS profile_Projected3DCut MODULES ${VTK_LIBRARIES})
    vtk_module_autoinit(TARGETS test_Projected3DCut MODULES ${VTK_LIBRARIES})
    vtk_module_autoinit(TARGETS test_SeededSplitSmoothing MODULES ${VTK_LIBRARIES})
    vtk_module_autoinit(TARGETS test_3DRenderLogging MODULES ${VTK_LIBRARIES})
    vtk_module_autoinit(TARGETS test_SliceViewer MODULES ${VTK_LIBRARIES})
    vtk_module_autoinit(TARGETS test_OrthoViewer MODULES ${VTK_LIBRARIES})
    vtk_module_autoinit(TARGETS test_OrthoViewerZoom MODULES ${VTK_LIBRARIES})
    vtk_module_autoinit(TARGETS test_ConnectedComponentSplit MODULES ${VTK_LIBRARIES})
    vtk_module_autoinit(TARGETS test_NonOverlappingTransfer MODULES ${VTK_LIBRARIES})
    vtk_module_autoinit(TARGETS test_ParallelInitialEdges MODULES ${VTK_LIBRARIES})
    vtk_module_autoinit(TARGETS test_WatershedPipeline MODULES ${VTK_LIBRARIES})
    if (USE_OMP)
        target_compile_definitions(test_SeededWatershedSplit PRIVATE USE_OMP)
        target_link_libraries(test_SeededWatershedSplit OpenMP::OpenMP_CXX)
        target_compile_definitions(profile_SliceViewer PRIVATE USE_OMP)
        target_compile_definitions(profile_Projected3DCut PRIVATE USE_OMP)
        target_compile_definitions(test_Projected3DCut PRIVATE USE_OMP)
        target_compile_definitions(test_SeededSplitSmoothing PRIVATE USE_OMP)
        target_compile_definitions(test_3DRenderLogging PRIVATE USE_OMP)
        target_compile_definitions(test_SliceViewer PRIVATE USE_OMP)
        target_compile_definitions(test_ITKSignalColorLookup PRIVATE USE_OMP)
        target_compile_definitions(test_SelectedSegmentationAutosave PRIVATE USE_OMP)
        target_compile_definitions(test_OrthoViewer PRIVATE USE_OMP)
        target_compile_definitions(test_OrthoViewerZoom PRIVATE USE_OMP)
        target_compile_definitions(test_ConnectedComponentSplit PRIVATE USE_OMP)
        target_compile_definitions(test_NonOverlappingTransfer PRIVATE USE_OMP)
        target_compile_definitions(test_ParallelInitialEdges PRIVATE USE_OMP)
        target_compile_definitions(test_WatershedPipeline PRIVATE USE_OMP)
        target_compile_definitions(test_FastMarkerReference PRIVATE USE_OMP)
        target_compile_definitions(test_BlockwiseFastMarker PRIVATE USE_OMP)
        target_compile_definitions(test_BoundaryComponentRelabel PRIVATE USE_OMP)
        target_compile_definitions(test_RagRegionMerger PRIVATE USE_OMP)
        target_link_libraries(profile_SliceViewer OpenMP::OpenMP_CXX)
        target_link_libraries(profile_Projected3DCut OpenMP::OpenMP_CXX)
        target_link_libraries(test_Projected3DCut OpenMP::OpenMP_CXX)
        target_link_libraries(test_SeededSplitSmoothing OpenMP::OpenMP_CXX)
        target_link_libraries(test_3DRenderLogging OpenMP::OpenMP_CXX)
        target_link_libraries(test_SliceViewer OpenMP::OpenMP_CXX)
        target_link_libraries(test_ITKSignalColorLookup OpenMP::OpenMP_CXX)
        target_link_libraries(test_SelectedSegmentationAutosave OpenMP::OpenMP_CXX)
        target_link_libraries(test_OrthoViewer OpenMP::OpenMP_CXX)
        target_link_libraries(test_OrthoViewerZoom OpenMP::OpenMP_CXX)
        target_link_libraries(test_ConnectedComponentSplit OpenMP::OpenMP_CXX)
        target_link_libraries(test_NonOverlappingTransfer OpenMP::OpenMP_CXX)
        target_link_libraries(test_ParallelInitialEdges OpenMP::OpenMP_CXX)
        target_link_libraries(test_WatershedPipeline OpenMP::OpenMP_CXX)
        target_link_libraries(test_FastMarkerReference OpenMP::OpenMP_CXX)
        target_link_libraries(test_BlockwiseFastMarker OpenMP::OpenMP_CXX)
        target_link_libraries(test_BoundaryComponentRelabel OpenMP::OpenMP_CXX)
        target_link_libraries(test_RagRegionMerger OpenMP::OpenMP_CXX)
    endif ()

    foreach(worker_test IN ITEMS WorkerThreads ParallelInitialEdges BlockwiseFastMarker BoundaryComponentRelabel)
        add_test(NAME ${worker_test}
                COMMAND ${CMAKE_COMMAND}
                    -DPROGRAM=$<TARGET_FILE:test_${worker_test}>
                    -P ${CMAKE_SOURCE_DIR}/examples/benchmarks/compare_worker_counts.cmake)
    endforeach()
    add_test(NAME RagRegionMerger COMMAND $<TARGET_FILE:test_RagRegionMerger>)
    add_test(NAME GraphDebugExport COMMAND $<TARGET_FILE:test_ParallelInitialEdges> --debug-export)
    add_test(NAME SeededWatershedSplit COMMAND $<TARGET_FILE:test_SeededWatershedSplit>)
    add_test(NAME ConnectedComponentSplit
            COMMAND $<TARGET_FILE:test_ConnectedComponentSplit>)
    add_test(NAME NonOverlappingTransfer
            COMMAND $<TARGET_FILE:test_NonOverlappingTransfer>)
    add_test(NAME OrthoViewerZoom COMMAND $<TARGET_FILE:test_OrthoViewerZoom>)
    add_test(NAME SplitPreviewAfterMerge COMMAND $<TARGET_FILE:test_SeededSplitSmoothing> --stale-preview)
    set_tests_properties(NonOverlappingTransfer OrthoViewerZoom SplitPreviewAfterMerge PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)
    if (TARGET ${SEGMENT_PUZZLER_QT_PACKAGE}::QOffscreenIntegrationPlugin)
        set_property(TEST NoteListDialog NonOverlappingTransfer OrthoViewerZoom SplitPreviewAfterMerge APPEND PROPERTY ENVIRONMENT
                "QT_QPA_PLATFORM_PLUGIN_PATH=$<TARGET_FILE_DIR:${SEGMENT_PUZZLER_QT_PACKAGE}::QOffscreenIntegrationPlugin>")
    endif ()
    add_test(NAME ITKSignalColorLookup
            COMMAND $<TARGET_FILE:test_ITKSignalColorLookup>)
    add_test(NAME SelectedSegmentationAutosave
            COMMAND $<TARGET_FILE:test_SelectedSegmentationAutosave>)
    add_test(NAME SplitApply COMMAND $<TARGET_FILE:test_Projected3DCut> --apply-only)
    add_test(NAME Projected3DScene
            COMMAND $<TARGET_FILE:test_Projected3DCut> --scene-only)
#    target_link_libraries(test_customwatershed ${SEGMENT_PUZZLER_ITK_LIBRARIES} ${SEGMENT_PUZZLER_QT_WIDGET_LIBRARIES} ${HDF5_CXX_LIBRARIES} ${HDF5_LIBRARIES})
#    target_link_libraries(test_watershed ${SEGMENT_PUZZLER_ITK_LIBRARIES} ${SEGMENT_PUZZLER_QT_WIDGET_LIBRARIES} ${HDF5_CXX_LIBRARIES} ${HDF5_LIBRARIES})
#    target_link_libraries(test_watershedControl ${SEGMENT_PUZZLER_ITK_LIBRARIES} ${SEGMENT_PUZZLER_QT_WIDGET_LIBRARIES} ${HDF5_CXX_LIBRARIES} ${HDF5_LIBRARIES})

    add_executable(test_RleImageStorage examples/viewers/test_rle_image_storage.cpp)
    add_executable(test_VoxelList examples/viewers/test_voxel_list.cpp src/utils/voxel.cpp src/utils/roi.cpp)
    set_target_properties(test_RleImageStorage test_VoxelList PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    target_link_libraries(test_RleImageStorage PRIVATE segmentpuzzler_image_storage)
    target_link_libraries(test_VoxelList PRIVATE segmentpuzzler_image_storage)
    add_test(NAME RleImageStorage COMMAND test_RleImageStorage)
    add_test(NAME VoxelList COMMAND test_VoxelList)

    add_custom_target(check_volume_storage
        COMMAND ${CMAKE_CTEST_COMMAND} --output-on-failure -R "^(VolumeRegionIO|RleImageStorage|VoxelList)$"
        DEPENDS test_VolumeRegionIO test_RleImageStorage test_VoxelList
        VERBATIM)
endif()

if (BUILD_BENCHMARKS)
    function(configure_benchmark_target target_name)
        target_include_directories(${target_name} PRIVATE ${CMAKE_SOURCE_DIR})
        set_target_properties(${target_name} PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
        target_link_libraries(${target_name} segmentpuzzler_worker_threads ${SEGMENT_PUZZLER_ITK_LIBRARIES})
        if (USE_OMP)
            target_compile_definitions(${target_name} PRIVATE USE_OMP)
            target_link_libraries(${target_name} OpenMP::OpenMP_CXX)
        endif ()
    endfunction()

    function(configure_perfetto_target target_name)
        if (SEGMENT_PUZZLER_PERFETTO_AVAILABLE)
            target_link_libraries(${target_name} segmentpuzzler_perfetto_sdk)
            target_compile_definitions(${target_name} PRIVATE
                    SEGMENT_PUZZLER_ENABLE_PERFETTO
                    SEGMENT_PUZZLER_HAS_PERFETTO=1)
        endif ()
    endfunction()

    add_executable(benchmark_distance_map
            examples/benchmarks/benchmark_distance_map.cpp
            examples/benchmarks/BenchmarkPerfettoTracing.cpp
            ${SRC_WATERSHED_HELPER_DEPS})
    configure_benchmark_target(benchmark_distance_map)
    configure_perfetto_target(benchmark_distance_map)

    add_executable(benchmark_ITKSignalColorLookup
            examples/benchmarks/benchmark_itk_signal_color_lookup.cpp
            src/utils/AppLogger.cpp)
    target_include_directories(benchmark_ITKSignalColorLookup PRIVATE ${CMAKE_SOURCE_DIR})
    set_target_properties(benchmark_ITKSignalColorLookup PROPERTIES
            AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    target_link_libraries(benchmark_ITKSignalColorLookup
            segmentpuzzler_worker_threads
            ${SEGMENT_PUZZLER_ITK_LIBRARIES}
            ${SEGMENT_PUZZLER_QT_WIDGET_LIBRARIES})
    if (USE_OMP)
        target_compile_definitions(benchmark_ITKSignalColorLookup PRIVATE USE_OMP)
        target_link_libraries(benchmark_ITKSignalColorLookup OpenMP::OpenMP_CXX)
    endif ()

    add_executable(cli_threshold_boundaries
            examples/benchmarks/cli_threshold_boundaries.cpp
            src/utils/DistanceMapCliIO.cpp)
    configure_benchmark_target(cli_threshold_boundaries)

    add_executable(cli_distance_map
            examples/benchmarks/cli_distance_map.cpp
            ${SRC_WATERSHED_HELPER_DEPS}
            src/utils/DistanceMapCliIO.cpp)
    configure_benchmark_target(cli_distance_map)

    add_executable(cli_extract_seeds
            examples/benchmarks/cli_extract_seeds.cpp
            src/utils/DistanceMapSeedExtractors.cpp
            src/utils/DistanceMapCliIO.cpp)
    configure_benchmark_target(cli_extract_seeds)

    add_executable(cli_watershed_from_seeds
            examples/benchmarks/cli_watershed_from_seeds.cpp
            ${SRC_WATERSHED_HELPER_DEPS}
            src/utils/DistanceMapCliIO.cpp)
    configure_benchmark_target(cli_watershed_from_seeds)

    add_executable(cli_watershed_agglomertion
            examples/benchmarks/cli_watershed_agglomertion.cpp
            ${SRC_WATERSHED_HELPER_DEPS}
            ${SRC_RAG_AGGLOMERATION}
            src/utils/DistanceMapCliIO.cpp)
    configure_benchmark_target(cli_watershed_agglomertion)

    add_executable(benchmark_watershed_agglomertion
            examples/benchmarks/benchmark_watershed_agglomertion.cpp
            examples/benchmarks/BenchmarkPerfettoTracing.cpp
            ${SRC_RAG_AGGLOMERATION}
            src/utils/DistanceMapCliIO.cpp)
    configure_benchmark_target(benchmark_watershed_agglomertion)
    configure_perfetto_target(benchmark_watershed_agglomertion)
endif ()


if (DEPLOY)
    if (APPLE)
        include(cmake/AppleDeploy.cmake)
    elseif (MSVC)
        include(cmake/WindowsDeploy.cmake)
    elseif (LINUX)
        include(cmake/UnixDeploy.cmake)
    endif ()
endif ()
