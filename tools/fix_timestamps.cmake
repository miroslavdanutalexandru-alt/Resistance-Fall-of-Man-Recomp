# Files dated in the future break the build: Ninja sees CMakeLists.txt newer than build.ninja and
# regenerates forever ("still dirty after 100 tries"). Zip and installer times are stored as local
# time without a time zone, so a release packed a few hours "ahead" of the player's time zone
# arrives with future dates (also a PC clock that was ahead and then corrected). This sets such
# files to the current time, the build folders' own files (build.ninja, CMakeCache.txt) included.
# build.bat runs it before every build (cmake -P tools/fix_timestamps.cmake), so Setup,
# Setup.exe --prepare (RecompLauncher) and a plain build.bat all get it.
# (A CMake script, not PowerShell: antivirus heuristics took the PowerShell version for "timestomping".)
cmake_minimum_required(VERSION 3.19)

if(NOT DEFINED ROOT)
  get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
endif()
file(TO_CMAKE_PATH "${ROOT}" ROOT)

string(TIMESTAMP now "%s" UTC)
set(fixed 0)
file(GLOB top LIST_DIRECTORIES true "${ROOT}/*")
foreach(entry IN LISTS top)
  get_filename_component(name "${entry}" NAME)
  if(name MATCHES "^(gamefiles|game|gamedata|shadercache|\\.git)$" OR IS_SYMLINK "${entry}")
    continue()
  endif()
  if(IS_DIRECTORY "${entry}")
    file(GLOB_RECURSE files LIST_DIRECTORIES false "${entry}/*")
  else()
    set(files "${entry}")
  endif()
  foreach(f IN LISTS files)
    file(TIMESTAMP "${f}" t "%s" UTC)
    if(t AND t GREATER now)
      # read-only files (some unzip tools keep the attribute) cannot get a new time
      file(CHMOD "${f}" FILE_PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ)
      file(TOUCH_NOCREATE "${f}")
      math(EXPR fixed "${fixed} + 1")
    endif()
  endforeach()
endforeach()
if(fixed)
  message("Fixed ${fixed} file(s) dated in the future (time zone of the download, or the PC clock); the build would loop otherwise.")
endif()
