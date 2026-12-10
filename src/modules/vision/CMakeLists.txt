# The vision module: the code that runs the models that read text in images and
# describe them, built against ONNX Runtime as a shared object the application
# loads at run time. See ADR-0111 and MOLE-477.
#
# **Why a module.** The same reason as Parquet's (ADR-0106): a binary linked to
# ONNX Runtime needs it to start, and reading text in images is something a Mole
# finds or does not find. Unlike Arrow, ONNX Runtime is carried rather than asked
# for: Microsoft's prebuilt library depends on glibc and libstdc++ alone, so it is
# installed beside the module, and the module finds it through an RPATH of
# $ORIGIN and nothing else does. scripts/fetch-onnxruntime.sh puts the pinned
# release where FindOnnxRuntime.cmake looks; without it, the module is simply
# not built.

# The algorithms, which need no runtime: where text is in a probability map, how
# a line is cut out along its axis, CTC decoding, the dictionary, the tokenizer,
# and images into tensors. A library of their own so the tests can hold them to
# their known answers on every build, with or without ONNX Runtime -- and
# position-independent, because the module links them.
add_library(mole_vision_algorithms STATIC
    OcrGeometry.h
    OcrGeometry.cpp
    OcrText.h
    OcrText.cpp
    SentencePiece.h
    SentencePiece.cpp
    ImageTensor.h
    ImageTensor.cpp)
set_target_properties(mole_vision_algorithms PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(mole_vision_algorithms PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(mole_vision_algorithms PUBLIC Qt6::Core Qt6::Gui PRIVATE mole_flags)

mole_optional_dependency(VISION
    SUMMARY "Text in images and image search"
    PACKAGE OnnxRuntime
    VERSION_FROM OnnxRuntime_VERSION
    FOUND "enabled (ONNX Runtime @VERSION@, as a module loaded at run time)"
    MISSING "disabled (run scripts/fetch-onnxruntime.sh build/onnxruntime)"
    CACHE_PREFIX MOLE_VISION)

if(MOLE_HAVE_VISION)
    add_library(mole_vision MODULE
        OrtModel.h
        OrtModel.cpp
        Ppocr.h
        Ppocr.cpp
        Siglip2.h
        Siglip2.cpp
        VisionModule.cpp)
    # mole-vision.so, found by that name and loaded by path, never linked.
    set_target_properties(mole_vision PROPERTIES
        PREFIX ""
        OUTPUT_NAME mole-vision
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/modules"
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
        # The runtime sits beside the module, in the build tree and installed
        # alike, and this is how the module finds it without anything on the
        # system knowing it is there.
        # The build tree uses the installed RPATH as it is, so a test that loads
        # the module proves $ORIGIN works, not an absolute path into the build.
        BUILD_WITH_INSTALL_RPATH ON
        INSTALL_RPATH "$ORIGIN")
    # The boundary header lives in the SDK, and that is all of Mole this needs.
    target_include_directories(mole_vision PRIVATE "${CMAKE_SOURCE_DIR}/src")
    target_link_libraries(mole_vision PRIVATE
        mole_vision_algorithms Qt6::Core Qt6::Gui OnnxRuntime::onnxruntime mole_flags)
    target_compile_definitions(mole_vision PRIVATE QT_NO_KEYWORDS)

    # The runtime beside the module in the build tree, under the name the module
    # records, so a build and its tests find it the way an install does.
    get_filename_component(_mole_ort_file "${OnnxRuntime_LIBRARY_FILE}" NAME)
    add_custom_command(TARGET mole_vision POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${OnnxRuntime_LIBRARY_FILE}" "${CMAKE_BINARY_DIR}/modules/${_mole_ort_file}"
        COMMAND ${CMAKE_COMMAND} -E create_symlink
            "${_mole_ort_file}" "${CMAKE_BINARY_DIR}/modules/${OnnxRuntime_SONAME}"
        VERBATIM)

    if(NOT MOLE_CORE_ONLY)
        include(GNUInstallDirs)
        install(TARGETS mole_vision LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}/mole/modules)
        # The library itself, and the name the module asks the loader for.
        install(FILES "${OnnxRuntime_LIBRARY_FILE}" DESTINATION ${CMAKE_INSTALL_LIBDIR}/mole/modules)
        install(CODE "execute_process(COMMAND \${CMAKE_COMMAND} -E create_symlink ${_mole_ort_file}
            \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_LIBDIR}/mole/modules/${OnnxRuntime_SONAME}\")")
        # ONNX Runtime vendors several libraries, and its licence asks for its
        # notices to travel with the binary.
        install(FILES "${OnnxRuntime_ROOT}/ThirdPartyNotices.txt" "${OnnxRuntime_ROOT}/LICENSE"
            DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/mole/onnxruntime)
    endif()
    set(MOLE_ONNXRUNTIME_FILE "${OnnxRuntime_LIBRARY_FILE}" CACHE INTERNAL "")
endif()
