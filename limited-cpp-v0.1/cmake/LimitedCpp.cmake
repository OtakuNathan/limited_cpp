# Apply to business targets only. CI should independently enforce the target list.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
function(limited_cpp_enable target root)
  if(NOT TARGET "${target}")
    message(FATAL_ERROR "Unknown Limited C++ target: ${target}")
  endif()
  if(NOT DEFINED LIMITED_CPP_CHECKER OR NOT EXISTS "${LIMITED_CPP_CHECKER}")
    message(FATAL_ERROR "Set LIMITED_CPP_CHECKER to the absolute checker.py path")
  endif()
  set_property(TARGET "${target}" PROPERTY CXX_COMPILER_LAUNCHER
    "${Python3_EXECUTABLE};${LIMITED_CPP_CHECKER};--root;${root};--launch;--")
endfunction()
