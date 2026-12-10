# Finds the ONNX Runtime the vision module builds against and carries.
#
# Not ONNX Runtime's own config: the prebuilt release ships one, and it names
# `lib64` and `include/onnxruntime`, neither of which the archive has, so it cannot
# be used as it is. This looks where scripts/fetch-onnxruntime.sh puts it --
# `MOLE_ONNXRUNTIME_ROOT`, by default `build/onnxruntime` in the source tree -- and
# nowhere else, so a build carries exactly the pinned library or none. See
# ADR-0111.
#
# Sets:
#   OnnxRuntime_FOUND
#   OnnxRuntime_VERSION       1.32.0, from the release's VERSION_NUMBER
#   OnnxRuntime_LIBRARY_FILE  the real file, libonnxruntime.so.<version>
#   OnnxRuntime_SONAME        libonnxruntime.so.1, what the module records
#   OnnxRuntime_ROOT          the prefix, which holds LICENSE and ThirdPartyNotices.txt
# and the imported target OnnxRuntime::onnxruntime.

set(MOLE_ONNXRUNTIME_ROOT "${CMAKE_SOURCE_DIR}/build/onnxruntime"
    CACHE PATH "Where scripts/fetch-onnxruntime.sh put ONNX Runtime")

find_path(OnnxRuntime_INCLUDE_DIR onnxruntime_cxx_api.h
    PATHS "${MOLE_ONNXRUNTIME_ROOT}/include" NO_DEFAULT_PATH)
find_file(OnnxRuntime_VERSION_FILE VERSION_NUMBER
    PATHS "${MOLE_ONNXRUNTIME_ROOT}" NO_DEFAULT_PATH)

# Cached rather than plain, because mole_optional_dependency() calls find_package
# from inside a function, and a plain variable set here would not reach the
# directory that asked.
set(OnnxRuntime_ROOT "${MOLE_ONNXRUNTIME_ROOT}" CACHE INTERNAL "")
if(OnnxRuntime_VERSION_FILE)
    file(STRINGS "${OnnxRuntime_VERSION_FILE}" OnnxRuntime_VERSION LIMIT_COUNT 1)
    string(STRIP "${OnnxRuntime_VERSION}" OnnxRuntime_VERSION)
    set(OnnxRuntime_VERSION "${OnnxRuntime_VERSION}" CACHE INTERNAL "")
    find_file(OnnxRuntime_LIBRARY_FILE "libonnxruntime.so.${OnnxRuntime_VERSION}"
        PATHS "${MOLE_ONNXRUNTIME_ROOT}/lib" NO_DEFAULT_PATH)
endif()

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(OnnxRuntime
    REQUIRED_VARS OnnxRuntime_INCLUDE_DIR OnnxRuntime_LIBRARY_FILE
    VERSION_VAR OnnxRuntime_VERSION)

if(OnnxRuntime_FOUND AND NOT TARGET OnnxRuntime::onnxruntime)
    string(REGEX MATCH "^[0-9]+" _mole_ort_major "${OnnxRuntime_VERSION}")
    set(OnnxRuntime_SONAME "libonnxruntime.so.${_mole_ort_major}" CACHE INTERNAL "")
    add_library(OnnxRuntime::onnxruntime SHARED IMPORTED)
    set_target_properties(OnnxRuntime::onnxruntime PROPERTIES
        IMPORTED_LOCATION "${OnnxRuntime_LIBRARY_FILE}"
        IMPORTED_SONAME "${OnnxRuntime_SONAME}"
        INTERFACE_INCLUDE_DIRECTORIES "${OnnxRuntime_INCLUDE_DIR}")
endif()
mark_as_advanced(OnnxRuntime_INCLUDE_DIR OnnxRuntime_VERSION_FILE OnnxRuntime_LIBRARY_FILE)
