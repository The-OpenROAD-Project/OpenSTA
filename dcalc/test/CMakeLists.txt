sta_module_tests("dcalc"
  TESTS
    case_analysis_leak
    ccs_ceff
    ccs_ceff_reduce
    ccs_ceff_scene_added
    ccs_vdd_zero
    incr_annotated_load_slew
    prima_report
)

add_subdirectory(cpp)
