# A Release installation can also contain a bin/Debug directory.
file(GLOB dlls "${sdk_dir}/*.dll")
if(NOT dlls)
  message(FATAL_ERROR "RedClawP2P installation has no runtime DLLs in ${sdk_dir}")
endif()
file(COPY ${dlls} DESTINATION "${dest_dir}")
