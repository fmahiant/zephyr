# SPDX-License-Identifier: Apache-2.0

zephyr_library()

zephyr_library_compile_definitions(NO_POSIX_CHEATS)

zephyr_library_sources(
  cmdline.c
  cpu_wait.c
  nsi_if.c
  irq_handler.c
  misc.c
  posix_arch_if.c
)

if(CONFIG_NATIVE_SIM_REBOOT)
  zephyr_library_sources(reboot.c)
  target_sources(native_simulator INTERFACE reboot_bottom.c)
endif()

# ZIL Co-Simulation support - always enabled for this board
# Add ZIL hardware models from board directory
target_sources(native_simulator INTERFACE
  ${CMAKE_CURRENT_LIST_DIR}/zil_hw_models/timer_model_zil.c
  ${CMAKE_CURRENT_LIST_DIR}/zil_hw_models/zmq_server_zil.c
  ${CMAKE_CURRENT_LIST_DIR}/zil_hw_models/zmq_tasks_zil.c
  ${CMAKE_CURRENT_LIST_DIR}/zil_hw_models/zil_variables.c
  ${CMAKE_CURRENT_LIST_DIR}/zil_hw_models/gpio_zil_model.c
  ${CMAKE_CURRENT_LIST_DIR}/zil_hw_models/adc_zil_model.c
)  # Include ZIL headers for native_simulator
  target_include_directories(native_simulator INTERFACE
    ${CMAKE_CURRENT_LIST_DIR}/zil_hw_models
  )
  
  # Include ZIL headers globally so drivers can access zil_variables.h
  zephyr_include_directories(${CMAKE_CURRENT_LIST_DIR}/zil_hw_models)
  
  # Link ZeroMQ and protobuf-c libraries for ZIL RPC server
  set_property(TARGET native_simulator APPEND PROPERTY RUNNER_LINK_LIBRARIES "-lprotobuf-c")
  set_property(TARGET native_simulator APPEND PROPERTY RUNNER_LINK_LIBRARIES "-lzmq")
  set_property(TARGET native_simulator APPEND PROPERTY RUNNER_LINK_LIBRARIES "-lpthread")
  
  message(STATUS "ZIL Co-Simulation extension enabled with ZeroMQ RPC server")
  
  # FMU Package Generation
  find_package(Python3 COMPONENTS Interpreter REQUIRED)
  
  # Paths
  set(MODEL_DESC_SCRIPT "${ZEPHYR_BASE}/boards/native/native_sim_zil/gen_model_description.py")
  set(ZIL_VAR_SCRIPT "${ZEPHYR_BASE}/boards/native/native_sim_zil/gen_zil_variables.py")
  set(MODEL_DESC_OUTPUT "${CMAKE_BINARY_DIR}/modelDescription.xml")
  set(ZIL_VAR_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/zil_variables_dts.c")
  set(FMU_SO_SOURCE "$ENV{HOME}/code/ZilFmu3/build/ZephyrFMU.so" CACHE FILEPATH "Path to pre-built ZephyrFMU.so")
  set(FMU_OUTPUT "${CMAKE_BINARY_DIR}/ZephyrFMU.fmu")
  
  # Generate zil_variables_dts.c for pre-registration (runs after DTS is generated)
  add_custom_command(
    OUTPUT ${ZIL_VAR_OUTPUT}
    COMMAND ${Python3_EXECUTABLE} ${ZIL_VAR_SCRIPT}
            ${CMAKE_BINARY_DIR}/zephyr/zephyr.dts
            ${ZIL_VAR_OUTPUT}
    DEPENDS ${ZIL_VAR_SCRIPT} ${CMAKE_BINARY_DIR}/zephyr/zephyr.dts
    COMMENT "Generating ZIL variable pre-registration from DTS"
    VERBATIM
  )
  
  # Create a target that depends on the generated file
  add_custom_target(zil_variables_gen ALL DEPENDS ${ZIL_VAR_OUTPUT})
  
  # Add generated file to native simulator sources
  target_sources(native_simulator INTERFACE ${ZIL_VAR_OUTPUT})
  
  # Generate modelDescription.xml from DTS (runs after DTS is generated)
  add_custom_command(
    OUTPUT ${MODEL_DESC_OUTPUT}
    COMMAND ${Python3_EXECUTABLE} ${MODEL_DESC_SCRIPT}
            --dts ${CMAKE_BINARY_DIR}/zephyr/zephyr.dts
            --output ${MODEL_DESC_OUTPUT}
    DEPENDS ${MODEL_DESC_SCRIPT} ${CMAKE_BINARY_DIR}/zephyr/zephyr.dts
    COMMENT "Generating modelDescription.xml from Zephyr DTS"
    VERBATIM
  )
  
  add_custom_target(zil_model_description DEPENDS ${MODEL_DESC_OUTPUT})
  
  # Package FMU (zip with modelDescription.xml + ZephyrFMU.so)
  if(EXISTS ${FMU_SO_SOURCE})
    add_custom_command(
      OUTPUT ${FMU_OUTPUT}
      COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/fmu_temp/binaries/x86_64-linux
      COMMAND ${CMAKE_COMMAND} -E copy ${MODEL_DESC_OUTPUT} ${CMAKE_BINARY_DIR}/fmu_temp/modelDescription.xml
      COMMAND ${CMAKE_COMMAND} -E copy ${FMU_SO_SOURCE} ${CMAKE_BINARY_DIR}/fmu_temp/binaries/x86_64-linux/ZephyrFMU.so
      COMMAND ${CMAKE_COMMAND} -E chdir ${CMAKE_BINARY_DIR}/fmu_temp
              ${CMAKE_COMMAND} -E tar cf ${FMU_OUTPUT} --format=zip -- .
      COMMAND ${CMAKE_COMMAND} -E remove_directory ${CMAKE_BINARY_DIR}/fmu_temp
      DEPENDS ${MODEL_DESC_OUTPUT} ${FMU_SO_SOURCE}
      COMMENT "Packaging ZephyrFMU.fmu"
      VERBATIM
    )
    
    add_custom_target(zil_package_fmu ALL DEPENDS ${FMU_OUTPUT})
    add_dependencies(zil_package_fmu zil_model_description)
    
    message(STATUS "FMU will be packaged at ${FMU_OUTPUT}")
    message(STATUS "Using ZephyrFMU.so from ${FMU_SO_SOURCE}")
  else()
    message(WARNING "ZephyrFMU.so not found at ${FMU_SO_SOURCE}")
    message(WARNING "Set -DFMU_SO_SOURCE=/path/to/ZephyrFMU.so to enable FMU packaging")
    message(STATUS "modelDescription.xml will be generated at ${MODEL_DESC_OUTPUT}")
  endif()

# End of ZIL Co-Simulation support

zephyr_include_directories(
  ${NSI_DIR}/common/src/include
  ${NSI_DIR}/native/src/include
)

zephyr_library_include_directories(
  ${ZEPHYR_BASE}/kernel/include
  ${ZEPHYR_BASE}/arch/posix/include
)

if(CONFIG_HAS_SDL)
  add_subdirectory(${ZEPHYR_BASE}/boards/native/common/sdl/ ${CMAKE_CURRENT_BINARY_DIR}/sdl)
endif()

add_subdirectory(${ZEPHYR_BASE}/boards/native/common/extra_args/
  ${CMAKE_CURRENT_BINARY_DIR}/extra_args
)

set(nsi_config_content
  ${nsi_config_content}
  "NSI_NATIVE=1"
)

include(../common/natsim_config.cmake)
