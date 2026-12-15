# Build the pinned codec privately. No runtime DLL or machine-wide installation.
include(ExternalProject)
set(UVF_TURBO_SOURCE "" CACHE PATH "Existing libjpeg-turbo 3.1.3 source tree for offline builds")
set(root "${CMAKE_CURRENT_BINARY_DIR}/uvf-jpeg")
if(UVF_TURBO_SOURCE)
  set(source SOURCE_DIR "${UVF_TURBO_SOURCE}")
else()
  set(source URL "https://codeload.github.com/libjpeg-turbo/libjpeg-turbo/tar.gz/refs/tags/3.1.3"
      URL_HASH SHA256=3a13a5ba767dc8264bc40b185e41368a80d5d5f945944d1dbaa4b2fb0099f4e5
      DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
endif()
if(MSVC)
  set(name turbojpeg-static.lib)
else()
  set(name libturbojpeg.a)
endif()
file(MAKE_DIRECTORY "${root}/source/src")
if(UVF_TURBO_SOURCE)
  set(headers "${UVF_TURBO_SOURCE}/src")
else()
  list(APPEND source SOURCE_DIR "${root}/source")
  set(headers "${root}/source/src")
endif()
set(archive "${root}/build/${name}")
if(CMAKE_CONFIGURATION_TYPES)
  set(archive "${root}/build/$<CONFIG>/${name}")
endif()
ExternalProject_Add(uvf_jpeg_build ${source}
  PREFIX "${root}" BINARY_DIR "${root}/build"
  CMAKE_ARGS "-DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}" -DENABLE_SHARED=OFF -DENABLE_STATIC=ON
    -DWITH_TOOLS=OFF -DWITH_TESTS=OFF -DWITH_CRT_DLL=ON -DCMAKE_POSITION_INDEPENDENT_CODE=ON
  BUILD_COMMAND "${CMAKE_COMMAND}" --build <BINARY_DIR> --config "$<IF:$<BOOL:$<CONFIG>>,$<CONFIG>,Release>" --target turbojpeg-static --parallel 3
  INSTALL_COMMAND "" BUILD_BYPRODUCTS "${archive}")
add_library(uvf_jpeg INTERFACE)
add_dependencies(uvf_jpeg uvf_jpeg_build)
target_include_directories(uvf_jpeg INTERFACE "${headers}")
target_link_libraries(uvf_jpeg INTERFACE "${archive}")
