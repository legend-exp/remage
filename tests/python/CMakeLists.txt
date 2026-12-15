file(
  GLOB _file_list
  RELATIVE ${PROJECT_SOURCE_DIR}
  macros/*.mac gdml/*.gdml *.py)

# copy them to the build area
foreach(_file ${_file_list})
  configure_file(${PROJECT_SOURCE_DIR}/${_file} ${PROJECT_BINARY_DIR}/${_file} COPYONLY)
endforeach()

add_test(NAME python/cli COMMAND "${REMAGE_PYEXE}" -q --help)
add_test(NAME python/cli-list-commands COMMAND "${REMAGE_PYEXE}" --list-commands)
set_tests_properties(
  python/cli-list-commands PROPERTIES PASS_REGULAR_EXPRESSION
                                      "/RMG/Generator/Confinement/Physical/AddVolume")

# run python tests using pytest
add_test(NAME python/pytest-wrapper COMMAND ${PYTHONPATH} -m pytest -vvv)

set_tests_properties(python/pytest-wrapper PROPERTIES LABELS "mt;extra")
