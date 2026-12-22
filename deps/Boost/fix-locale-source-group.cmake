# Boost 1.84's Boost.Locale passes include/boost/locale.hpp to source_group(TREE include/boost/locale ...).
# Newer CMake (4.x, used by current GitHub Windows runners) rejects that as "not a prefix of file".
# Those lines only sort files into folders inside Visual Studio, so dropping the header from the TREE list is safe.
set(_f "libs/locale/CMakeLists.txt")
if (EXISTS "${_f}")
    file(READ "${_f}" _c)
    string(REPLACE
        "list(FILTER sources_inc EXCLUDE REGEX \"^src/\")"
        "list(FILTER sources_inc EXCLUDE REGEX \"^src/\")\nlist(FILTER sources_inc EXCLUDE REGEX \"locale\\\\.hpp$\")"
        _c "${_c}")
    file(WRITE "${_f}" "${_c}")
    message(STATUS "Patched Boost.Locale source_group for newer CMake")
endif ()
