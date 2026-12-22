# collect auxiliary files
file(
  GLOB _aux
  RELATIVE ${PROJECT_SOURCE_DIR}
  macros/* gdml/*.gdml gdml/*.xml run-test-*.sh *.py)

# copy them to the build area
foreach(_file ${_aux})
  configure_file(${PROJECT_SOURCE_DIR}/${_file} ${PROJECT_BINARY_DIR}/${_file} COPYONLY)
endforeach()

add_test(NAME processes/innerbrem-run COMMAND ${PYTHONPATH} ./innerbrem_run_sims.py
                                              ${REMAGE_PYEXE})
set_tests_properties(processes/innerbrem-run PROPERTIES LABELS "extra;val;val-only" FIXTURES_SETUP
                                                        innerbrem-output-fixture)

add_test(NAME processes/innerbrem-plot COMMAND ${PYTHONPATH} innerbrem_plot_effect.py)
set_tests_properties(
  processes/innerbrem-plot PROPERTIES LABELS "extra;val;val-only" FIXTURES_REQUIRED
                                      innerbrem-output-fixture)

add_test(NAME processes/dump-physics COMMAND ${PYTHONPATH} ./dump_physics.py ${REMAGE_PYEXE})
set_tests_properties(processes/dump-physics PROPERTIES LABELS val)

add_test(NAME processes/selective-ekin-min COMMAND ${PYTHONPATH} -m pytest -s -vvv
                                                   selective_ekin_min.py)
set_tests_properties(processes/selective-ekin-min PROPERTIES LABELS extra)

add_test(NAME processes/innerbrem-conservation COMMAND ${PYTHONPATH} -m pytest -s -vvv
                                                       innerbrem_conservation.py)
set_tests_properties(processes/innerbrem-conservation PROPERTIES LABELS extra)

add_test(NAME processes/innerbrem-process-name COMMAND ${PYTHONPATH} -m pytest -s -vvv
                                                       innerbrem_process_name.py)
set_tests_properties(processes/innerbrem-process-name PROPERTIES LABELS extra)

# the faster inner bremsstrahlung sampling relies on an upper bound of the emission probability
add_executable(test-innerbrem-bound EXCLUDE_FROM_ALL test-innerbrem-bound.cc)
target_link_libraries(test-innerbrem-bound PUBLIC remage)
add_test(NAME processes/build-test-innerbrem-bound
         COMMAND "${CMAKE_COMMAND}" --build "${CMAKE_BINARY_DIR}" --config "$<CONFIG>" --target
                 test-innerbrem-bound)
set_tests_properties(processes/build-test-innerbrem-bound PROPERTIES FIXTURES_SETUP
                                                                     innerbrem-bound-fixture)
add_test(NAME processes/innerbrem-bound COMMAND test-innerbrem-bound)
set_tests_properties(processes/innerbrem-bound PROPERTIES FIXTURES_REQUIRED
                                                          innerbrem-bound-fixture)

# the Coulomb correction of the inner bremsstrahlung spectrum, against reference values
add_executable(test-innerbrem-coulomb EXCLUDE_FROM_ALL test-innerbrem-coulomb.cc)
target_link_libraries(test-innerbrem-coulomb PUBLIC remage)
add_test(NAME processes/build-test-innerbrem-coulomb
         COMMAND "${CMAKE_COMMAND}" --build "${CMAKE_BINARY_DIR}" --config "$<CONFIG>" --target
                 test-innerbrem-coulomb)
set_tests_properties(processes/build-test-innerbrem-coulomb PROPERTIES FIXTURES_SETUP
                                                                       innerbrem-coulomb-fixture)
add_test(NAME processes/innerbrem-coulomb COMMAND test-innerbrem-coulomb)
set_tests_properties(processes/innerbrem-coulomb PROPERTIES FIXTURES_REQUIRED
                                                            innerbrem-coulomb-fixture)
