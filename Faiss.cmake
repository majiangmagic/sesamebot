# Pinned Windows x64 CPU binaries. The import libraries use the MSVC release runtime.
if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR CMAKE_SYSTEM_PROCESSOR MATCHES "[Aa][Rr][Mm]")
    message(FATAL_ERROR "The bundled FAISS build requires Windows x64 MSVC")
endif()

# Keep the MSVC STL layout compatible with the prebuilt FAISS DLL in every configuration.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
add_compile_definitions($<$<CONFIG:Debug>:_ITERATOR_DEBUG_LEVEL=0>)

function(sesame_conda_package name archive hash)
    set(destination "${CMAKE_BINARY_DIR}/dependencies/${archive}")
    if(NOT EXISTS "${destination}/.complete")
        file(MAKE_DIRECTORY "${destination}")
        set(package "${destination}/${archive}.conda")
        if(EXISTS "${package}")
            file(SHA256 "${package}" actual_hash)
        endif()
        if(NOT actual_hash STREQUAL hash)
            find_program(SESAME_CURL NAMES curl.exe curl REQUIRED)
            execute_process(COMMAND "${SESAME_CURL}" --fail --silent --show-error --location
                --retry 2 --connect-timeout 10 --max-time 120
                "https://conda.anaconda.org/conda-forge/win-64/${archive}.conda"
                --output "${package}" COMMAND_ERROR_IS_FATAL ANY)
            file(SHA256 "${package}" actual_hash)
            if(NOT actual_hash STREQUAL hash)
                message(FATAL_ERROR "Unexpected checksum for ${archive}.conda")
            endif()
        endif()
        file(ARCHIVE_EXTRACT INPUT "${package}" DESTINATION "${destination}")
        file(GLOB payload "${destination}/pkg-*.tar.zst")
        file(ARCHIVE_EXTRACT INPUT "${payload}" DESTINATION "${destination}")
        file(WRITE "${destination}/.complete" "")
    endif()
    set(${name} "${destination}/Library" PARENT_SCOPE)
endfunction()

sesame_conda_package(faiss_dir libfaiss-1.10.0-cpu_openblas_hca119dc_0
    2512d8d7de45ce07f85110ce437f7996694cf30e386d9150a05370a88615fef1)
sesame_conda_package(blas_dir libopenblas-0.3.29-pthreads_head3c61_0
    fbf704748b8a95a476f84cb3827dea4be95ba94cee3e88ed3d967058238ca291)

add_library(sesame-faiss SHARED IMPORTED)
set_target_properties(sesame-faiss PROPERTIES
    IMPORTED_IMPLIB "${faiss_dir}/lib/faiss.lib"
    IMPORTED_LOCATION "${faiss_dir}/bin/faiss.dll"
    INTERFACE_INCLUDE_DIRECTORIES "${faiss_dir}/include")

# Copy at configure time so every core executable, including tests, can load FAISS.
file(MAKE_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
configure_file("${faiss_dir}/bin/faiss.dll" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/faiss.dll" COPYONLY)
configure_file("${blas_dir}/bin/openblas.dll" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/openblas.dll" COPYONLY)
