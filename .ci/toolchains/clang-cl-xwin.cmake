set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR AMD64)

set(_ol_xwin_dir "${OPENLOADER_XWIN_DIR}")
if(NOT _ol_xwin_dir)
  set(_ol_xwin_dir "$ENV{OPENLOADER_XWIN_DIR}")
endif()
if(NOT _ol_xwin_dir OR NOT EXISTS "${_ol_xwin_dir}/crt/include")
  message(FATAL_ERROR "OPENLOADER_XWIN_DIR must point to an xwin splat directory")
endif()

find_program(OL_CLANG_CL NAMES clang-cl REQUIRED)
find_program(OL_LLD_LINK NAMES lld-link REQUIRED)
find_program(OL_LLVM_LIB NAMES llvm-lib REQUIRED)
find_program(OL_LLVM_RC NAMES llvm-rc REQUIRED)
find_program(OL_LLVM_MT NAMES llvm-mt REQUIRED)
find_program(OL_LLVM_ML NAMES llvm-ml REQUIRED)

set(CMAKE_C_COMPILER "${OL_CLANG_CL}")
set(CMAKE_CXX_COMPILER "${OL_CLANG_CL}")
set(CMAKE_LINKER "${OL_LLD_LINK}")
set(CMAKE_AR "${OL_LLVM_LIB}")
set(CMAKE_RC_COMPILER "${OL_LLVM_RC}")
set(CMAKE_MT "${OL_LLVM_MT}")
# The patching engine's link thunk is MASM; llvm-ml assembles it for x64 with -m64.
set(CMAKE_ASM_MASM_COMPILER "${OL_LLVM_ML}")
set(CMAKE_ASM_MASM_FLAGS_INIT "-m64")

set(CMAKE_C_COMPILER_TARGET x86_64-pc-windows-msvc)
set(CMAKE_CXX_COMPILER_TARGET x86_64-pc-windows-msvc)

# Allow Ubuntu's Clang to pair with newer MSVC STL headers fetched by xwin and strip local paths from outputs.
set(_ol_inc_flags "-fuse-ld=lld-link /Brepro /D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH /imsvc\"${_ol_xwin_dir}/crt/include\" /imsvc\"${_ol_xwin_dir}/sdk/include/ucrt\" /imsvc\"${_ol_xwin_dir}/sdk/include/um\" /imsvc\"${_ol_xwin_dir}/sdk/include/shared\" \"/clang:-ffile-prefix-map=${_ol_xwin_dir}=xwin\" \"/clang:-fdebug-prefix-map=${_ol_xwin_dir}=xwin\"")
set(_ol_lib_flags "/Brepro /PDBALTPATH:%_PDB% /libpath:\"${_ol_xwin_dir}/crt/lib/x86_64\" /libpath:\"${_ol_xwin_dir}/sdk/lib/ucrt/x86_64\" /libpath:\"${_ol_xwin_dir}/sdk/lib/um/x86_64\"")

set(CMAKE_C_FLAGS_INIT "${_ol_inc_flags}")
set(CMAKE_CXX_FLAGS_INIT "${_ol_inc_flags}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_ol_lib_flags}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${_ol_lib_flags}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${_ol_lib_flags}")
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
