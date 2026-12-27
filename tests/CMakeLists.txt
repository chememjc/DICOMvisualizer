# Core tests. DV_TEST_DICOM_DIR points at the study (tests needing it are skipped if absent).
set(DV_TEST_DICOM_DIR "${CMAKE_SOURCE_DIR}/local/data/mri_lumbar" CACHE PATH "DICOM study directory used by the tests")

add_executable(test_core test_core.cpp)
target_link_libraries(test_core PRIVATE dicomcore)

foreach(t dicom_parser jpeg_synthetic nifti_roundtrip nrrd_roundtrip affinity jpeg_vs_gdcm
          stack_geometry stack_splitting load_stack)
  add_test(NAME core_${t} COMMAND test_core ${t} ${DV_TEST_DICOM_DIR})
  set_tests_properties(core_${t} PROPERTIES SKIP_RETURN_CODE 77)
endforeach()

if(TARGET dicomproc)
  # any study will do: the public knee MRI when the local study is absent
  set(_dv_cli_study "${DV_TEST_DICOM_DIR}")
  if(NOT EXISTS "${_dv_cli_study}")
    set(_dv_cli_study "${CMAKE_SOURCE_DIR}/testdata/mr_knee_01")
  endif()
  add_test(NAME cli_list COMMAND dicomproc list ${_dv_cli_study})
  set_tests_properties(cli_list PROPERTIES PASS_REGULAR_EXPRESSION "stacks;" )
  add_test(NAME cli_help COMMAND dicomproc help convert)
  add_test(NAME cli_info COMMAND dicomproc info ${_dv_cli_study})
  if(NOT EXISTS "${_dv_cli_study}")
    set_tests_properties(cli_list cli_info PROPERTIES DISABLED TRUE)
  endif()
endif()

# ---- DICOM robustness tests (test_dicom.cpp); real-data cases skip (77) when data is absent
# Local data root (aliases under data/, phi_denylist.txt) and public test data, derived
# from DV_TEST_DICOM_DIR (<root>/local/data/<alias>) unless set explicitly.
get_filename_component(_dv_data_dir "${DV_TEST_DICOM_DIR}" DIRECTORY)
get_filename_component(_dv_local_dir "${_dv_data_dir}" DIRECTORY)
get_filename_component(_dv_root_dir "${_dv_local_dir}" DIRECTORY)
set(DV_LOCAL_DIR "${_dv_local_dir}" CACHE PATH "local data root: data/<alias> study links and phi_denylist.txt")
set(DV_TESTDATA_DIR "${_dv_root_dir}/testdata" CACHE PATH "public DICOM test data (one directory per alias)")
add_executable(test_dicom test_dicom.cpp)
target_link_libraries(test_dicom PRIVATE dicomcore)
if(DV_HAVE_GDCM)
  target_include_directories(test_dicom PRIVATE ${GDCM_INCLUDE_DIRS})
  target_link_libraries(test_dicom PRIVATE gdcmMSFF gdcmDSED gdcmCommon)
endif()
foreach(t syntaxes rle jpeg_baseline gdcm_syntaxes padding enhanced tilt irregular duplicates mixed_geometry
          filtering ranking large color phi real_ct_temporal real_ct_iac real_load_local real_load_testdata
          real_codecs real_scan_speed)
  add_test(NAME dicom_${t} COMMAND test_dicom ${t} WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
  set_tests_properties(dicom_${t} PROPERTIES SKIP_RETURN_CODE 77
                       ENVIRONMENT "DV_LOCAL_DIR=${DV_LOCAL_DIR};DV_TESTDATA_DIR=${DV_TESTDATA_DIR}")
endforeach()
set_tests_properties(dicom_real_load_local dicom_real_load_testdata PROPERTIES TIMEOUT 900)
if(TARGET dicomproc)
  add_test(NAME dicom_real_privacy COMMAND test_dicom real_privacy $<TARGET_FILE:dicomproc>
           WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
  set_tests_properties(dicom_real_privacy PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 900
                       ENVIRONMENT "DV_LOCAL_DIR=${DV_LOCAL_DIR};DV_TESTDATA_DIR=${DV_TESTDATA_DIR}")
endif()

# ---- render / measure tests (test_render.cpp, test_compose.sh)
add_executable(test_render test_render.cpp)
target_link_libraries(test_render PRIVATE dicomcore)
foreach(t sample_plane conventions curved csa measure png overlay)
  add_test(NAME render_${t} COMMAND test_render ${t} WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endforeach()
if(TARGET dicomproc)
  add_test(NAME render_cli COMMAND test_render cli $<TARGET_FILE:dicomproc> WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
  set_tests_properties(render_cli PROPERTIES SKIP_RETURN_CODE 77)
endif()

# ---- processing pipeline tests (test_processing.cpp)
add_executable(test_processing test_processing.cpp)
target_link_libraries(test_processing PRIVATE dicomcore)
foreach(t json tissue_roundtrip resample classify mc_sphere glb_roundtrip mesh_formats channel_detection project_real project_capped)
  add_test(NAME proc_${t} COMMAND test_processing ${t} ${DV_TEST_DICOM_DIR} WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
  set_tests_properties(proc_${t} PROPERTIES SKIP_RETURN_CODE 77)
endforeach()
set_tests_properties(proc_project_real PROPERTIES TIMEOUT 900)

# ---- MR/CT generalization tests (test_presets.cpp). Real-data studies live next to
# DV_TEST_DICOM_DIR (local/data/<alias>); tests needing an absent study are skipped (77).
get_filename_component(DV_TEST_DATA_DIR_DEFAULT "${DV_TEST_DICOM_DIR}" DIRECTORY)
set(DV_TEST_DATA_DIR "${DV_TEST_DATA_DIR_DEFAULT}" CACHE PATH "directory holding the local test studies")
add_executable(test_presets test_presets.cpp)
target_link_libraries(test_presets PRIVATE dicomcore)
foreach(t preset_autoselect stack_roles signed_ranges body_mask_negative classify_parity ct_phantom legacy_project
          preset_schema muscle_dominated ct_stack_rules)
  add_test(NAME presets_${t} COMMAND test_presets ${t} WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
  set_tests_properties(presets_${t} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
endforeach()
foreach(t presets_parse legacy_v1)
  add_test(NAME presets_${t} COMMAND test_presets ${t} ${CMAKE_SOURCE_DIR} WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
  set_tests_properties(presets_${t} PROPERTIES SKIP_RETURN_CODE 77)
endforeach()
add_test(NAME presets_lumbar_gpu COMMAND test_presets lumbar_gpu ${DV_TEST_DICOM_DIR}
         ${CMAKE_SOURCE_DIR}/tests/baselines/mri_lumbar_gpu.txt WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
add_test(NAME presets_lumbar_cpu COMMAND test_presets lumbar_cpu ${DV_TEST_DICOM_DIR}
         ${CMAKE_SOURCE_DIR}/tests/baselines/mri_lumbar_cpu.txt WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
add_test(NAME presets_lumbar_bone_gpu COMMAND test_presets lumbar_bone_gpu ${DV_TEST_DICOM_DIR}
         ${CMAKE_SOURCE_DIR}/tests/baselines/mri_lumbar_bone_gpu.txt WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
add_test(NAME presets_lumbar_bone_cpu COMMAND test_presets lumbar_bone_cpu ${DV_TEST_DICOM_DIR}
         ${CMAKE_SOURCE_DIR}/tests/baselines/mri_lumbar_bone_cpu.txt WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
add_test(NAME presets_ct_temporal_forced COMMAND test_presets real_ct ${DV_TEST_DATA_DIR}/ct_temporal_a HU=3
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
add_test(NAME presets_ct_iac_auto COMMAND test_presets real_ct ${DV_TEST_DATA_DIR}/ct_iac_b
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(presets_lumbar_gpu presets_lumbar_cpu presets_lumbar_bone_gpu presets_lumbar_bone_cpu presets_ct_temporal_forced presets_ct_iac_auto
                     PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 900 RUN_SERIAL TRUE)
# Real-data class-volume expectations (tests/data_expectations.json); label "data", skipped (77)
# when a study is absent.
foreach(a ct_head_01 ct_chest_01 ct_abdpelvis_contrast_01 ct_foot_01 ct_hip_implant_01 ct_wholebody_01 ct_cspine_01
          enh_ct_01 ct_temporal_a ct_iac_b mr_brain_01 mr_knee_01 mr_shoulder_01 mr_abd_dixon_01 mr_prostate_01
          mr_cspine_01 mr_tspine_01 mr_breast_01 mri_lumbar)
  add_test(NAME data_${a} COMMAND test_presets data_study ${a} ${CMAKE_SOURCE_DIR}/tests/data_expectations.json
           ${DV_TESTDATA_DIR} ${DV_TEST_DATA_DIR} WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
  set_tests_properties(data_${a} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600 LABELS data RUN_SERIAL TRUE)
endforeach()
# references / preset refs in sync with docs/research/threshold_sources.json
find_program(DV_PYTHON3 python3)
if(DV_PYTHON3)
  add_test(NAME references_in_sync COMMAND ${DV_PYTHON3} ${CMAKE_SOURCE_DIR}/tools/make_references.py --check)
endif()
if(TARGET dicomproc)
  add_test(NAME cli_presets_list COMMAND dicomproc presets)
  set_tests_properties(cli_presets_list PROPERTIES PASS_REGULAR_EXPRESSION "ct_default.*mr_spine")
  add_test(NAME cli_presets_show COMMAND dicomproc presets ct_default)
  set_tests_properties(cli_presets_show PROPERTIES PASS_REGULAR_EXPRESSION "cortical_bone.*HU \\[700, 2900\\]")
endif()

# ---- dicomview GUI/CLI tests (only when Xvfb and xdotool exist; need a built dicomview and a project cache)
if(TARGET dicomview)
  find_program(DICOMVIEW_XVFB Xvfb)
  find_program(DICOMVIEW_XDOTOOL xdotool)
  find_program(DICOMVIEW_XVFBRUN xvfb-run)
  if(DICOMVIEW_XVFB AND DICOMVIEW_XDOTOOL AND TARGET dicomproc)
    # CLI suite (headless viewer + dicomproc) then GUI suite, on a private Xvfb display (:97)
    add_test(NAME viewer_cli_gui COMMAND ${CMAKE_SOURCE_DIR}/tests/gui/run_all.sh)
    set_tests_properties(viewer_cli_gui PROPERTIES TIMEOUT 3600 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE
                         ENVIRONMENT "DICOMVIEW=$<TARGET_FILE:dicomview>;DICOMVIEW_TEST_DICOM=${DV_TEST_DICOM_DIR};DICOMPROC=$<TARGET_FILE:dicomproc>;TEST_VIEWER_CORE=$<TARGET_FILE:test_viewer_core>")
  elseif(APPLE AND TARGET dicomproc)
    # macOS: CLI suite (hidden windows) then run_gui_tests_mac.sh (real windows) in the logged-in desktop session
    add_test(NAME viewer_cli_gui COMMAND ${CMAKE_SOURCE_DIR}/tests/gui/run_all.sh)
    set_tests_properties(viewer_cli_gui PROPERTIES TIMEOUT 5400 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE
                         ENVIRONMENT "DICOMVIEW=$<TARGET_FILE:dicomview>;DICOMVIEW_TEST_DICOM=${DV_TEST_DICOM_DIR};DICOMPROC=$<TARGET_FILE:dicomproc>;TEST_VIEWER_CORE=$<TARGET_FILE:test_viewer_core>")
  elseif(WIN32 AND TARGET dicomproc)
    # Windows: the same two suites in Git Bash (the bash of Git, not the WSL launcher in System32), on the
    # desktop of the logged-in user; registered only when Git for Windows is found
    find_package(Git QUIET)
    if(GIT_EXECUTABLE)
      get_filename_component(_dv_git_dir "${GIT_EXECUTABLE}" DIRECTORY)
      find_program(DICOMVIEW_GIT_BASH bash PATHS "${_dv_git_dir}/../bin" "${_dv_git_dir}/../../bin" NO_DEFAULT_PATH)
    endif()
    if(DICOMVIEW_GIT_BASH)
      add_test(NAME viewer_cli_gui COMMAND ${DICOMVIEW_GIT_BASH} ${CMAKE_SOURCE_DIR}/tests/gui/run_all.sh)
      set_tests_properties(viewer_cli_gui PROPERTIES TIMEOUT 5400 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE
                           ENVIRONMENT "DICOMVIEW=$<TARGET_FILE:dicomview>;DICOMVIEW_TEST_DICOM=${DV_TEST_DICOM_DIR};DICOMPROC=$<TARGET_FILE:dicomproc>;TEST_VIEWER_CORE=$<TARGET_FILE:test_viewer_core>")
    endif()
  endif()
endif()

# ---- export / image writer / annotation / volume rendering tests (test_writers.cpp)
add_executable(test_writers test_writers.cpp)
target_link_libraries(test_writers PRIVATE dicomcore)
foreach(t model_glb model_gltf model_obj model_stl model_ply model_3mf model_variants model_blender
          image_png image_jpeg image_tiff
          annot_text annot_legend annot_scalebar annot_orientation annot_cube annot_figure
          vr_slab vr_mip vr_clip vr_label vr_tf_json vr_perf)
  add_test(NAME writers_${t} COMMAND test_writers ${t} ${CMAKE_CURRENT_BINARY_DIR}/writers_out
           WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
  set_tests_properties(writers_${t} PROPERTIES SKIP_RETURN_CODE 77)
endforeach()
set_tests_properties(writers_model_blender PROPERTIES TIMEOUT 300)

# ---- standalone algorithms (test_ct_bone.cpp, test_mr_bone.cpp, test_isolate.cpp)
# default: the ct_temporal_a alias next to the MRI study alias
get_filename_component(_dv_data_dir "${DV_TEST_DICOM_DIR}" DIRECTORY)
set(DV_TEST_CT_DIR "${_dv_data_dir}/ct_temporal_a" CACHE PATH "CT study used by the CT bone timing test")
add_executable(test_ct_bone test_ct_bone.cpp)
target_link_libraries(test_ct_bone PRIVATE dicomcore)
foreach(t plates plates_air sphere slabs gpu_equal anisotropic noise_floor analysis real_ct field_mesh_real)
  add_test(NAME ctbone_${t} COMMAND test_ct_bone ${t} ${DV_TEST_CT_DIR})
  set_tests_properties(ctbone_${t} PROPERTIES SKIP_RETURN_CODE 77)
endforeach()
set_tests_properties(ctbone_real_ct ctbone_field_mesh_real PROPERTIES TIMEOUT 600)
add_executable(test_isolate test_isolate.cpp)
target_link_libraries(test_isolate PRIVATE dicomcore)
foreach(t seed_cc erosion_split speed roi islands holes edits)
  add_test(NAME isolate_${t} COMMAND test_isolate ${t} ${CMAKE_CURRENT_BINARY_DIR})
endforeach()
# wall-clock requirement (< 1 s): do not share the machine with other tests
set_tests_properties(isolate_speed PROPERTIES RUN_SERIAL TRUE)
set_tests_properties(ctbone_real_ct PROPERTIES RUN_SERIAL TRUE)   # has a time limit
add_executable(test_bone_pipeline test_bone_pipeline.cpp)
target_link_libraries(test_bone_pipeline PRIVATE dicomcore)
foreach(t settings policy field_mesh locked_smooth field_band mr_classes post_filter)
  add_test(NAME bonepipe_${t} COMMAND test_bone_pipeline ${t} ${CMAKE_CURRENT_BINARY_DIR})
endforeach()
add_executable(test_mr_bone test_mr_bone.cpp)
target_link_libraries(test_mr_bone PRIVATE dicomcore)
foreach(t long_bone long_bone_t1 long_bone_t2fs long_bone_all vertebra real_lumbar)
  add_test(NAME mrbone_${t} COMMAND test_mr_bone ${t} ${DV_TEST_DICOM_DIR} ${CMAKE_CURRENT_BINARY_DIR}/mrbone_png)
  set_tests_properties(mrbone_${t} PROPERTIES SKIP_RETURN_CODE 77)
endforeach()
set_tests_properties(mrbone_real_lumbar PROPERTIES TIMEOUT 600)

# ---- viewer / CLI integration core pieces (test_viewer_core.cpp): window presets, project
# tools (edit layer file, bone classes, field meshes, isolation, export items), figures
add_executable(test_viewer_core test_viewer_core.cpp)
target_link_libraries(test_viewer_core PRIVATE dicomcore)
foreach(t window_presets bone_classes field_mesh isolation edits_file apply_volume export_items figure_spec figure_render)
  add_test(NAME vcore_${t} COMMAND test_viewer_core ${t} ${CMAKE_CURRENT_BINARY_DIR}/vcore_out
           WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endforeach()
