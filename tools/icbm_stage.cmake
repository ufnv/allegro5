# ICBM_STAGE: builds the Allegro libraries ICBM links and copies them, with the
# merged headers and the package's deps, into the game's own folder
# (<ICBM_DIR>/allegro5, stage_for_icbm.py). Injected by configure_release.cmd
# with -DCMAKE_PROJECT_INCLUDE=<this file>; Allegro's own CMake files stay
# untouched. Stages only from the branch ICBM_BRANCH (default icbm-hdr).
#
# ICBM_DEBUG_CRT=ON (configure_release.cmd <src> mtd, build folder build_mtd):
# the same libraries compiled with the debug CRT (/MTd instead of /MT, still
# RelWithDebInfo, no DEBUGMODE) for ICBM's Debug configurations; its ICBM_STAGE
# copies only the libraries into <ICBM_DIR>/allegro5/lib/mtd. The normal tree's
# ICBM_STAGE builds and stages that tree too (ICBM_STAGE_DEBUG_CRT, default ON),
# configuring it on first use, so both copies always come from the same commit.

include_guard(GLOBAL)

get_filename_component(_icbm_default_dir "${CMAKE_SOURCE_DIR}/../../ICBM" ABSOLUTE)
set(ICBM_DIR "${_icbm_default_dir}" CACHE PATH "ICBM checkout the libraries are staged into")
set(ICBM_BRANCH "icbm-hdr" CACHE STRING "Allegro branch ICBM is built from (staging refuses any other)")
set(ICBM_STAGE_SCRIPT "${CMAKE_CURRENT_LIST_DIR}/stage_for_icbm.py")
option(ICBM_DEBUG_CRT "Build with the debug CRT (/MTd) for ICBM's Debug configurations" OFF)
option(ICBM_STAGE_DEBUG_CRT "ICBM_STAGE also builds and stages the /MTd libraries (build_mtd)" ON)

# Allegro's Common.cmake puts /MT into each library's COMPILE_FLAGS unless
# CMAKE_BUILD_TYPE is Debug (which would also bring DEBUGMODE, -debug names
# and /Od): switch those to /MTd instead.
function(icbm_use_debug_crt)
  foreach(t IN LISTS ALLEGRO_TARGETS)
    if(TARGET ${t})
      get_target_property(f ${t} COMPILE_FLAGS)
      if(f)
        string(REGEX REPLACE "(^| )/MT( |$)" "\\1/MTd\\2" f "${f}")
        set_target_properties(${t} PROPERTIES COMPILE_FLAGS "${f}")
      endif()
    endif()
  endforeach()
  message(STATUS "ICBM_DEBUG_CRT: libraries built with /MTd")
endfunction()

function(icbm_add_stage_target)
  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_Interpreter_FOUND)
    set(py "${Python3_EXECUTABLE}")
  else()
    find_program(ICBM_PY_LAUNCHER py REQUIRED)
    set(py "${ICBM_PY_LAUNCHER}" -3)
  endif()

  # the libraries in ICBM\allegro5\lib
  set(libs allegro allegro_main allegro_image allegro_primitives allegro_font
      allegro_ttf allegro_audio allegro_acodec allegro_color allegro_dialog
      allegro_memfile allegro_physfs allegro_video)
  set(deps)
  foreach(t IN LISTS libs)
    if(TARGET ${t})
      list(APPEND deps ${t})
    else()
      message(WARNING "ICBM_STAGE: no target ${t} (addon not configured?)")
    endif()
  endforeach()

  if(ICBM_DEBUG_CRT)
    add_custom_target(ICBM_STAGE
      COMMAND ${py} -I "${ICBM_STAGE_SCRIPT}" "${CMAKE_SOURCE_DIR}" "${ICBM_DIR}"
              --config $<CONFIG> --require-branch "${ICBM_BRANCH}"
              --build-dir "${CMAKE_BINARY_DIR}" --debug-crt
      COMMENT "Staging the /MTd Allegro libraries into ${ICBM_DIR}/allegro5/lib/mtd"
      VERBATIM)
  else()
    set(mtd_cmds)
    if(ICBM_STAGE_DEBUG_CRT)
      set(mtd_cmds COMMAND "${CMAKE_COMMAND}"
          "-DSRC=${CMAKE_SOURCE_DIR}" "-DBLD=${CMAKE_SOURCE_DIR}/build_mtd"
          "-DCONFIGURE=${CMAKE_CURRENT_FUNCTION_LIST_DIR}/configure_release.cmd"
          -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/icbm_stage_mtd.cmake")
    endif()
    add_custom_target(ICBM_STAGE
      COMMAND ${py} -I "${ICBM_STAGE_SCRIPT}" "${CMAKE_SOURCE_DIR}" "${ICBM_DIR}"
              --config $<CONFIG> --require-branch "${ICBM_BRANCH}"
              --build-dir "${CMAKE_BINARY_DIR}"
      ${mtd_cmds}
      COMMENT "Staging Allegro into ${ICBM_DIR}/allegro5"
      VERBATIM)
  endif()
  add_dependencies(ICBM_STAGE ${deps})
  message(STATUS "ICBM_STAGE: stages into ${ICBM_DIR}/allegro5 (branch ${ICBM_BRANCH})")
endfunction()

# after the whole tree is configured, when every library target exists
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL icbm_add_stage_target)
if(ICBM_DEBUG_CRT)
  cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL icbm_use_debug_crt)
endif()
