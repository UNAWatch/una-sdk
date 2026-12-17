cmake_minimum_required(VERSION 3.21)
project(una-sdk-host-tests CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE BOOL "Export compile commands for host tests" FORCE)

if(MSVC)
    add_compile_options(/W4 /utf-8)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

set(UNA_SDK_ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")

include(${CMAKE_CURRENT_LIST_DIR}/cmake/FetchGoogleTest.cmake)

# coreJSON backs the SDK JSON reader/writer (Running settings + calibrator store).
set(COREJSON_DIR "${UNA_SDK_ROOT}/ThirdParty/coreJSON/source")
if(NOT IS_DIRECTORY "${COREJSON_DIR}/include")
    message(FATAL_ERROR
        "coreJSON sources not found at ${COREJSON_DIR}. "
        "Initialize submodules: git submodule update --init --recursive"
    )
endif()

add_library(sdk_host_test_support STATIC
    support/KernelTestDoubles.cpp
    "${UNA_SDK_ROOT}/Libs/Source/UnaLogger/Logger.cpp"
)

target_include_directories(sdk_host_test_support PUBLIC
    "${CMAKE_CURRENT_LIST_DIR}/support"
    "${UNA_SDK_ROOT}/Libs/Header"
)

add_executable(una-sdk-host-tests
    appconfig/AppConfig_test.cpp
    apps/Running/Settings_test.cpp
    apps/Running/SettingsSerializer_test.cpp
    apps/Running/ActivitySummarySerializer_test.cpp
    calibration/OutdoorStrideCalibrator_test.cpp
    calibration/StrideLut_test.cpp
    calibration/StrideMath_test.cpp
    calibration/CadenceStrideModel_test.cpp
    calibration/TreadmillSpeedEstimator_test.cpp
    fit/FitWriter_test.cpp
    fit/FitProfile_test.cpp
    fit/FitRoundTrip_test.cpp
    fit/RecordingMarker_test.cpp
    fit/FitWorkoutReader_test.cpp
    fit/FitWorkoutWriter_test.cpp
    workout/WorkoutEngine_test.cpp
    workout/TargetGauge_test.cpp
    workout/WorkoutAlerts_test.cpp
    workout/WorkoutLibrary_test.cpp
    workout/StepLabel_test.cpp
    apps/Running/ActivityWriter_test.cpp
    apps/Running/RunAlerts_test.cpp
    apps/Running/RunAlertsSettings_test.cpp
    apps/Running/LapCompare_test.cpp
    sensorlayer/HeartRateParser_test.cpp
    sensorlayer/HeartRateExParser_test.cpp
    sensorlayer/RrIntervalParser_test.cpp
    simulator/FileSystemMock_test.cpp
    simulator/Automation_test.cpp
    sensorlayer/GyroscopeParser_test.cpp
    sensorlayer/MagneticFieldParser_test.cpp
    sensorlayer/MagneticFieldRawParser_test.cpp
    sensorlayer/SensorConnection_test.cpp
    metrics/MonotonicCounter_test.cpp
    metrics/DeltaCounter_test.cpp
    metrics/SpeedSmoother_test.cpp
    metrics/GpsSpeedFilter_test.cpp
    metrics/VariableCounter_test.cpp
    utils/ClockTime_test.cpp
    utils/Utils_test.cpp
    utils/CopyUtf8_test.cpp
    utils/AlignedAlloc_test.cpp
    utils/FixedQueue_test.cpp
    utils/FirmwareVersion_test.cpp
    json/JsonStreamReader_test.cpp
    variant/VariantConfig_test.cpp
    support/KernelTestDoubles_test.cpp
    apps/Alarm/AlarmManager_test.cpp
    apps/Stopwatch/Stopwatch_test.cpp
    apps/Timer/TimerManager_test.cpp
    apps/Timer/Commands_test.cpp
    apps/ABC/HeadingFilter_test.cpp
    apps/ABC/AltitudeTracker_test.cpp
    apps/Nap/NapSession_test.cpp
    "${UNA_SDK_ROOT}/Examples/Apps/Alarm/Software/Libs/Sources/AlarmManager.cpp"
    "${UNA_SDK_ROOT}/Examples/Apps/Timer/Software/Libs/Sources/TimerManager.cpp"
    "${UNA_SDK_ROOT}/Examples/Apps/Running/Software/Libs/Sources/SettingsSerializer.cpp"
    "${UNA_SDK_ROOT}/Examples/Apps/Running/Software/Libs/Sources/ActivitySummarySerializer.cpp"
    "${UNA_SDK_ROOT}/Examples/Apps/Running/Software/Libs/Sources/ActivityWriter.cpp"
    "${UNA_SDK_ROOT}/Examples/Apps/Running/Software/Libs/Sources/RunAlerts.cpp"
    "${UNA_SDK_ROOT}/Libs/Source/Calibration/OutdoorStrideCalibrator.cpp"
    "${UNA_SDK_ROOT}/Libs/Source/Calibration/StrideLut.cpp"
    "${UNA_SDK_ROOT}/Libs/Source/Calibration/CadenceStrideModel.cpp"
    "${UNA_SDK_ROOT}/Libs/Source/Calibration/TreadmillSpeedEstimator.cpp"
    "${UNA_SDK_ROOT}/Libs/Source/Fit/FitCrc.cpp"
    "${UNA_SDK_ROOT}/Libs/Source/Fit/FitWriter.cpp"
    "${UNA_SDK_ROOT}/Libs/Source/Fit/FitRecordCadence.cpp"
    "${UNA_SDK_ROOT}/Libs/Source/Fit/RecordingMarker.cpp"
    "${UNA_SDK_ROOT}/Libs/Source/Fit/FitWorkoutReader.cpp"
    "${UNA_SDK_ROOT}/Libs/Source/Fit/FitWorkoutWriter.cpp"
    "${UNA_SDK_ROOT}/Libs/Source/Workout/WorkoutEngine.cpp"
    "${UNA_SDK_ROOT}/Libs/Source/Workout/Intervals.cpp"
    "${UNA_SDK_ROOT}/Libs/Source/Workout/TargetGauge.cpp"
    "${UNA_SDK_ROOT}/Libs/Source/Workout/WorkoutAlerts.cpp"
    "${UNA_SDK_ROOT}/Libs/Source/Workout/WorkoutLibrary.cpp"
    "${UNA_SDK_ROOT}/Libs/Source/Workout/ScheduleState.cpp"
    "${UNA_SDK_ROOT}/Libs/Source/Workout/StepLabel.cpp"
    "${UNA_SDK_ROOT}/Libs/Source/SensorLayer/SensorConnection.cpp"
    "${UNA_SDK_ROOT}/Libs/Source/AppConfig/AppConfig.cpp"
    "${UNA_SDK_ROOT}/Libs/Source/JSON/JsonStreamReader.cpp"
    "${UNA_SDK_ROOT}/Libs/Source/Variant/VariantConfig.cpp"
    "${UNA_SDK_ROOT}/Libs/Source/JSON/JsonStreamWriter.cpp"
    "${COREJSON_DIR}/core_json.c"
    "${UNA_SDK_ROOT}/Libs/Source/Simulator/Kernel/Mock/FileSystem.cpp"
    "${UNA_SDK_ROOT}/Libs/Source/Wrappers/StdLibWrappers.c"
)
# FIT encoding is covered by the SDK::Fit tests (fit/*) and the Running
# ActivityWriter smoke test (apps/Running/ActivityWriter_test.cpp).

target_include_directories(una-sdk-host-tests PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}"
    "${UNA_SDK_ROOT}/Libs/Header"
    "${COREJSON_DIR}/include"
    "${UNA_SDK_ROOT}/Examples/Apps/Alarm/Software/Libs/Header"
    "${UNA_SDK_ROOT}/Examples/Apps/Running/Software/Libs/Header"
    "${UNA_SDK_ROOT}/Examples/Apps/Stopwatch/Software/Libs/Header"
    "${UNA_SDK_ROOT}/Examples/Apps/Timer/Software/Libs/Header"
    # Last, so their Commands.hpp never shadows Timer's: the tests below
    # include only the plain logic classes from these.
    "${UNA_SDK_ROOT}/Examples/Apps/ABC/Software/Libs/Header"
    "${UNA_SDK_ROOT}/Examples/Apps/Nap/Software/Libs/Header"
)

find_package(Threads REQUIRED)

target_link_libraries(una-sdk-host-tests PRIVATE
    sdk_host_test_support
    GTest::gtest_main
    GTest::gmock
    Threads::Threads
)

enable_testing()
add_test(NAME una-sdk-host-tests COMMAND una-sdk-host-tests)

# TrackRun keeps its tests with the app; they build and run here too.
add_subdirectory("${UNA_SDK_ROOT}/Examples/Apps/TrackRun/Tests/Host" trackrun)
