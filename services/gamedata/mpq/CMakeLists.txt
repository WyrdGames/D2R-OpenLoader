# The MPQ file reader, host-neutral: CustomTable and the compat string import read packed mod archives with it.
add_library(ol_mpq STATIC src/mpq_archive.cpp)
add_library(openloader::mpq ALIAS ol_mpq)
target_include_directories(ol_mpq PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(ol_mpq PUBLIC cxx_std_20)
