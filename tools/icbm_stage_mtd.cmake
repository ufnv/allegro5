# Run by the normal tree's ICBM_STAGE (cmake -P): configures <src>/build_mtd
# with the debug CRT on first use (configure_release.cmd <src> mtd), then builds
# its ICBM_STAGE, which copies the /MTd libraries into ICBM's allegro5/lib/mtd.
#   cmake -DSRC=<allegro> -DBLD=<allegro>/build_mtd -DCONFIGURE=<configure_release.cmd> -P icbm_stage_mtd.cmake

if(NOT EXISTS "${BLD}/ICBM_STAGE.vcxproj")
  file(TO_NATIVE_PATH "${CONFIGURE}" cfg)
  file(TO_NATIVE_PATH "${SRC}" src)
  message(STATUS "Configuring ${BLD} (debug CRT)")
  execute_process(COMMAND cmd /c "${cfg}" "${src}" mtd RESULT_VARIABLE rc)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "configuring ${BLD} failed (${rc})")
  endif()
endif()

message(STATUS "Building the /MTd Allegro libraries in ${BLD}")
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${BLD}" --config RelWithDebInfo
                        --parallel --target ICBM_STAGE -- -v:m -nologo
                RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "building ${BLD} failed (${rc})")
endif()
