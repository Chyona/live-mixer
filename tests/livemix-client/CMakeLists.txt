cmake_minimum_required(VERSION 3.21)
project(LiveMixClientTests LANGUAGES CXX)

# 独立的客户端测试工程：只读取 LiveMix/src 下的源码文件，不修改 LiveMix 的
# CMakeLists.txt 或任何产品代码。
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

if(MSVC)
    # 测试源码包含中文字符串字面量，与 LiveMix 主工程保持一致按 UTF-8 解析。
    add_compile_options(/utf-8)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Sql Svg Test Widgets
                                      OpenGLWidgets Multimedia MultimediaWidgets)

set(LIVEMIX_SRC "${CMAKE_CURRENT_SOURCE_DIR}/../../clients/desktop/src")

# 含 Q_OBJECT 的服务头文件手动用 moc 生成：AUTOMOC 对源码树外的绝对路径会生成
# 不可用的相对 include。每个目标输出到独立的 moc 文件名，避免多个目标并行构建
# 时同时写同一个 moc 文件（Windows MSBuild 并行构建下会出现 Permission denied）。
set(LIVEMIX_MOC_SERVICES
    BackendConnectivity
    ClipTaskManager
    ClipTaskRunner
    DraftDownloader
    DraftDownloadManager
    UpdateService
    VideoExporter
    VideoExportManager
)
foreach(_moc_service IN LISTS LIVEMIX_MOC_SERVICES)
    set(_moc_src "${LIVEMIX_SRC}/services/${_moc_service}.cpp")
    if(EXISTS "${_moc_src}")
        set_source_files_properties("${_moc_src}" PROPERTIES SKIP_AUTOMOC TRUE)
    endif()
endforeach()
set_source_files_properties(
    "${LIVEMIX_SRC}/media/RecordingService.cpp"
    PROPERTIES SKIP_AUTOMOC TRUE)

function(livemix_add_service_moc target)
    foreach(_service IN LISTS ARGN)
        set(_moc_header "${LIVEMIX_SRC}/services/${_service}.h")
        set(_moc_out "${CMAKE_CURRENT_BINARY_DIR}/moc_${target}_${_service}.cpp")
        add_custom_command(
            OUTPUT "${_moc_out}"
            COMMAND Qt6::moc -I "${LIVEMIX_SRC}" -o "${_moc_out}" "${_moc_header}"
            DEPENDS "${_moc_header}" Qt6::moc
            VERBATIM)
        target_sources(${target} PRIVATE "${_moc_out}")
    endforeach()
endfunction()

function(livemix_add_recording_service_moc target)
    set(_moc_header "${LIVEMIX_SRC}/media/RecordingService.h")
    set(_moc_out "${CMAKE_CURRENT_BINARY_DIR}/moc_${target}_RecordingService.cpp")
    add_custom_command(
        OUTPUT "${_moc_out}"
        COMMAND Qt6::moc -I "${LIVEMIX_SRC}" -o "${_moc_out}" "${_moc_header}"
        DEPENDS "${_moc_header}" Qt6::moc
        VERBATIM)
    target_sources(${target} PRIVATE "${_moc_out}")
endfunction()

set(LIVEMIX_CORE_SOURCES
    ${LIVEMIX_SRC}/data/ClipTypes.cpp
    ${LIVEMIX_SRC}/data/LlmModels.cpp
    ${LIVEMIX_SRC}/data/StudioData.cpp
    ${LIVEMIX_SRC}/services/CaptionTiming.cpp
    ${LIVEMIX_SRC}/services/SrtExport.cpp
    ${LIVEMIX_SRC}/core/MediaUtils.cpp
    ${LIVEMIX_SRC}/oral/OralTypes.cpp
    ${LIVEMIX_SRC}/oral/OralTrimPlan.cpp
    ${LIVEMIX_SRC}/mixcut/MixcutTypes.cpp
    ${LIVEMIX_SRC}/mixcut/MixcutEditPlanBuilder.cpp
)

add_executable(tst_livemix_core
    tst_livemix_core.cpp
    ${LIVEMIX_CORE_SOURCES}
)
target_include_directories(tst_livemix_core PRIVATE "${LIVEMIX_SRC}")
target_link_libraries(tst_livemix_core PRIVATE Qt6::Core Qt6::Gui Qt6::Test)

add_executable(tst_livemix_api
    tst_livemix_api.cpp
    ${LIVEMIX_SRC}/api/HttpClient.cpp
    ${LIVEMIX_SRC}/api/AsrClient.cpp
    ${LIVEMIX_SRC}/api/LlmClient.cpp
    ${LIVEMIX_SRC}/data/LlmModels.cpp
    ${LIVEMIX_SRC}/oral/OralAsrClient.cpp
    ${LIVEMIX_SRC}/data/ClipTypes.cpp
    ${LIVEMIX_SRC}/data/StudioData.cpp
    ${LIVEMIX_SRC}/oral/OralTypes.cpp
)
target_include_directories(tst_livemix_api PRIVATE "${LIVEMIX_SRC}")
target_link_libraries(tst_livemix_api PRIVATE Qt6::Core Qt6::Gui Qt6::Network Qt6::Test)

add_executable(fake_ffmpeg
    fake_ffmpeg.cpp
)

add_executable(tst_livemix_persistence
    tst_livemix_persistence.cpp
    ${LIVEMIX_SRC}/core/AppConfig.cpp
    ${LIVEMIX_SRC}/core/CacheCleaner.cpp
    ${LIVEMIX_SRC}/core/ClientIdentity.cpp
    ${LIVEMIX_SRC}/core/CrashHandler.cpp
    ${LIVEMIX_SRC}/core/DraftDirectory.cpp
    ${LIVEMIX_SRC}/core/Logger.cpp
    ${LIVEMIX_SRC}/core/MediaUtils.cpp
    ${LIVEMIX_SRC}/core/ServiceEndpoints.cpp
    ${LIVEMIX_SRC}/services/BackendConnectivity.cpp
    ${LIVEMIX_SRC}/services/TelemetryService.cpp
    ${LIVEMIX_SRC}/data/ClipTypes.cpp
    ${LIVEMIX_SRC}/data/MediaRepository.cpp
    ${LIVEMIX_SRC}/media/FfmpegLocator.cpp
    ${LIVEMIX_SRC}/media/MediaProbe.cpp
    ${LIVEMIX_SRC}/media/RecordingService.cpp
    ${LIVEMIX_SRC}/model/PromptCatalog.cpp
)
target_include_directories(tst_livemix_persistence PRIVATE "${LIVEMIX_SRC}")
target_link_libraries(tst_livemix_persistence PRIVATE
    Qt6::Core Qt6::Network Qt6::Sql Qt6::Test)
add_dependencies(tst_livemix_persistence fake_ffmpeg)
livemix_add_service_moc(tst_livemix_persistence BackendConnectivity)
livemix_add_recording_service_moc(tst_livemix_persistence)

add_executable(tst_livemix_logic
    tst_livemix_logic.cpp
    ${LIVEMIX_SRC}/api/HttpClient.cpp
    ${LIVEMIX_SRC}/core/MediaUtils.cpp
    ${LIVEMIX_SRC}/data/ClipTypes.cpp
    ${LIVEMIX_SRC}/data/DigitalData.cpp
    ${LIVEMIX_SRC}/data/StudioData.cpp
    ${LIVEMIX_SRC}/media/AsrAudioChunker.cpp
    ${LIVEMIX_SRC}/media/AudioDenoiser.cpp
    ${LIVEMIX_SRC}/media/FfmpegLocator.cpp
    ${LIVEMIX_SRC}/media/FfmpegUtils.cpp
    ${LIVEMIX_SRC}/media/MediaProbe.cpp
    ${LIVEMIX_SRC}/mixcut/MixcutMediaUtils.cpp
    ${LIVEMIX_SRC}/mixcut/MixcutSfxCatalog.cpp
    ${LIVEMIX_SRC}/mixcut/MixcutTtsClient.cpp
    ${LIVEMIX_SRC}/mixcut/MixcutTypes.cpp
    ${LIVEMIX_SRC}/oral/OralCoverPrompts.cpp
    ${LIVEMIX_SRC}/oral/OralEditPlanBuilder.cpp
    ${LIVEMIX_SRC}/oral/OralSfxCatalog.cpp
    ${LIVEMIX_SRC}/oral/OralTypes.cpp
    ${LIVEMIX_SRC}/services/CaptionTiming.cpp
)
target_include_directories(tst_livemix_logic PRIVATE "${LIVEMIX_SRC}")
target_link_libraries(tst_livemix_logic PRIVATE
    Qt6::Core Qt6::Gui Qt6::Network Qt6::Test)
if(WIN32)
    # FfmpegUtils 在 Windows 上通过 Restart Manager 查询占用文件的进程。
    target_link_libraries(tst_livemix_logic PRIVATE Rstrtmgr)
endif()

add_executable(tst_livemix_resilience
    tst_livemix_resilience.cpp
    ${LIVEMIX_SRC}/api/HttpClient.cpp
    ${LIVEMIX_SRC}/api/AsrClient.cpp
    ${LIVEMIX_SRC}/api/LlmClient.cpp
    ${LIVEMIX_SRC}/data/ClipTypes.cpp
    ${LIVEMIX_SRC}/data/LlmModels.cpp
    ${LIVEMIX_SRC}/data/StudioData.cpp
    ${LIVEMIX_SRC}/oral/OralAsrClient.cpp
    ${LIVEMIX_SRC}/oral/OralCoverClient.cpp
    ${LIVEMIX_SRC}/oral/OralCoverPrompts.cpp
    ${LIVEMIX_SRC}/oral/OralTypes.cpp
)
target_include_directories(tst_livemix_resilience PRIVATE "${LIVEMIX_SRC}")
target_link_libraries(tst_livemix_resilience PRIVATE
    Qt6::Core Qt6::Gui Qt6::Network Qt6::Test)

add_executable(tst_livemix_telemetry
    tst_livemix_telemetry.cpp
    ${LIVEMIX_SRC}/core/AppConfig.cpp
    ${LIVEMIX_SRC}/core/ClientIdentity.cpp
    ${LIVEMIX_SRC}/core/CrashHandler.cpp
    ${LIVEMIX_SRC}/core/DraftDirectory.cpp
    ${LIVEMIX_SRC}/core/Logger.cpp
    ${LIVEMIX_SRC}/core/ServiceEndpoints.cpp
    ${LIVEMIX_SRC}/services/BackendConnectivity.cpp
    ${LIVEMIX_SRC}/services/TelemetryService.cpp
)
target_include_directories(tst_livemix_telemetry PRIVATE "${LIVEMIX_SRC}")
target_link_libraries(tst_livemix_telemetry PRIVATE
    Qt6::Core Qt6::Network Qt6::Test)
livemix_add_service_moc(tst_livemix_telemetry BackendConnectivity)

add_executable(livemix_probe
    livemix_probe.cpp
    ${LIVEMIX_SRC}/core/ClientIdentity.cpp
    ${LIVEMIX_SRC}/core/CrashHandler.cpp
    ${LIVEMIX_SRC}/core/Logger.cpp
)
target_include_directories(livemix_probe PRIVATE "${LIVEMIX_SRC}")
target_link_libraries(livemix_probe PRIVATE Qt6::Core)

add_executable(tst_livemix_process
    tst_livemix_process.cpp
)
target_link_libraries(tst_livemix_process PRIVATE Qt6::Core Qt6::Test)
add_dependencies(tst_livemix_process livemix_probe)

if(WIN32)
    # 测试专用：模拟 Windows 静默安装器的暂存准备与命名事件握手（仅测试使用）。
    # 不依赖 Qt；静态链接运行库，复制到任意目录（更新缓存/临时目录）都能独立运行。
    add_executable(fake_installer fake_installer.cpp)
    set_target_properties(fake_installer PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded")
endif()

add_executable(tst_livemix_update
    tst_livemix_update.cpp
    ${LIVEMIX_SRC}/core/AppConfig.cpp
    ${LIVEMIX_SRC}/core/ClientIdentity.cpp
    ${LIVEMIX_SRC}/core/CrashHandler.cpp
    ${LIVEMIX_SRC}/core/DraftDirectory.cpp
    ${LIVEMIX_SRC}/core/Logger.cpp
    ${LIVEMIX_SRC}/core/ServiceEndpoints.cpp
    ${LIVEMIX_SRC}/services/BackendConnectivity.cpp
    ${LIVEMIX_SRC}/services/TelemetryService.cpp
    ${LIVEMIX_SRC}/services/UpdateService.cpp
)
target_include_directories(tst_livemix_update PRIVATE "${LIVEMIX_SRC}")
target_link_libraries(tst_livemix_update PRIVATE
    Qt6::Core Qt6::Gui Qt6::Network Qt6::Widgets Qt6::Test)
livemix_add_service_moc(tst_livemix_update BackendConnectivity UpdateService)
# 只读校验安装器脚本与客户端约定的握手事件名/兜底地址，不修改 LiveMix 源码。
get_filename_component(LIVEMIX_LIVEMIX_DIR "${LIVEMIX_SRC}" DIRECTORY)
target_compile_definitions(tst_livemix_update PRIVATE
    "LIVEMIX_LIVEMIX_DIR=\"${LIVEMIX_LIVEMIX_DIR}\"")
if(WIN32)
    add_dependencies(tst_livemix_update fake_installer)
endif()

add_executable(tst_livemix_remote_services
    tst_livemix_remote_services.cpp
    ${LIVEMIX_SRC}/api/AssetsClient.cpp
    ${LIVEMIX_SRC}/api/CapCutMateClient.cpp
    ${LIVEMIX_SRC}/api/HttpClient.cpp
    ${LIVEMIX_SRC}/core/AppConfig.cpp
    ${LIVEMIX_SRC}/core/ClientIdentity.cpp
    ${LIVEMIX_SRC}/core/CrashHandler.cpp
    ${LIVEMIX_SRC}/core/DraftDirectory.cpp
    ${LIVEMIX_SRC}/core/Logger.cpp
    ${LIVEMIX_SRC}/core/MediaUtils.cpp
    ${LIVEMIX_SRC}/core/ServiceEndpoints.cpp
    ${LIVEMIX_SRC}/data/ClipTypes.cpp
    ${LIVEMIX_SRC}/data/MediaRepository.cpp
    ${LIVEMIX_SRC}/services/BackendConnectivity.cpp
    ${LIVEMIX_SRC}/services/DraftDownloader.cpp
    ${LIVEMIX_SRC}/services/DraftDownloadManager.cpp
    ${LIVEMIX_SRC}/services/TelemetryService.cpp
    ${LIVEMIX_SRC}/services/VideoExporter.cpp
    ${LIVEMIX_SRC}/services/VideoExportManager.cpp
)
target_include_directories(tst_livemix_remote_services PRIVATE "${LIVEMIX_SRC}")
target_link_libraries(tst_livemix_remote_services PRIVATE
    Qt6::Core Qt6::Gui Qt6::Network Qt6::Sql Qt6::Test)
livemix_add_service_moc(tst_livemix_remote_services
    BackendConnectivity
    DraftDownloader
    DraftDownloadManager
    VideoExporter
    VideoExportManager)

add_executable(tst_livemix_clip_queue
    tst_livemix_clip_queue.cpp
    ${LIVEMIX_SRC}/core/AppConfig.cpp
    ${LIVEMIX_SRC}/core/ClientIdentity.cpp
    ${LIVEMIX_SRC}/core/CrashHandler.cpp
    ${LIVEMIX_SRC}/core/DraftDirectory.cpp
    ${LIVEMIX_SRC}/core/Logger.cpp
    ${LIVEMIX_SRC}/core/MediaUtils.cpp
    ${LIVEMIX_SRC}/core/ServiceEndpoints.cpp
    ${LIVEMIX_SRC}/data/ClipTypes.cpp
    ${LIVEMIX_SRC}/data/MediaRepository.cpp
    ${LIVEMIX_SRC}/services/BackendConnectivity.cpp
    ${LIVEMIX_SRC}/services/ClipTaskManager.cpp
    ${LIVEMIX_SRC}/services/ClipTaskRules.cpp
    ${LIVEMIX_SRC}/services/ClipConcurrencyBudget.cpp
    ${LIVEMIX_SRC}/services/TelemetryService.cpp
)
target_include_directories(tst_livemix_clip_queue PRIVATE "${LIVEMIX_SRC}")
target_link_libraries(tst_livemix_clip_queue PRIVATE
    Qt6::Core Qt6::Network Qt6::Sql Qt6::Test)
livemix_add_service_moc(tst_livemix_clip_queue
    BackendConnectivity
    ClipTaskManager
    ClipTaskRunner)

add_executable(tst_livemix_ui
    tst_livemix_ui.cpp
    ${LIVEMIX_SRC}/app/ApplicationStyle.cpp
    ${LIVEMIX_SRC}/core/AppConfig.cpp
    ${LIVEMIX_SRC}/core/ClientIdentity.cpp
    ${LIVEMIX_SRC}/core/CrashHandler.cpp
    ${LIVEMIX_SRC}/core/DraftDirectory.cpp
    ${LIVEMIX_SRC}/core/Logger.cpp
    ${LIVEMIX_SRC}/core/MediaUtils.cpp
    ${LIVEMIX_SRC}/core/ServiceEndpoints.cpp
    ${LIVEMIX_SRC}/media/FfmpegLocator.cpp
    ${LIVEMIX_SRC}/media/FfmpegUtils.cpp
    ${LIVEMIX_SRC}/media/MediaProbe.cpp
    ${LIVEMIX_SRC}/services/BackendConnectivity.cpp
    ${LIVEMIX_SRC}/services/TelemetryService.cpp
    ${LIVEMIX_SRC}/data/LlmModels.cpp
    ${LIVEMIX_SRC}/ui/Controls.cpp
    ${LIVEMIX_SRC}/ui/Icons.cpp
    ${LIVEMIX_SRC}/ui/ModelSelect.cpp
    ${LIVEMIX_SRC}/ui/Overlays.cpp
    ${LIVEMIX_SRC}/ui/VideoPreview.cpp
)
target_include_directories(tst_livemix_ui PRIVATE "${LIVEMIX_SRC}")
target_link_libraries(tst_livemix_ui PRIVATE
    Qt6::Core Qt6::Gui Qt6::Network Qt6::Svg Qt6::Test Qt6::Widgets
    Qt6::OpenGLWidgets Qt6::Multimedia Qt6::MultimediaWidgets)
livemix_add_service_moc(tst_livemix_ui BackendConnectivity)
if(WIN32)
    target_link_libraries(tst_livemix_ui PRIVATE Rstrtmgr)
endif()

enable_testing()
add_test(NAME tst_livemix_core COMMAND tst_livemix_core)
add_test(NAME tst_livemix_api COMMAND tst_livemix_api)
add_test(NAME tst_livemix_persistence COMMAND tst_livemix_persistence)
add_test(NAME tst_livemix_logic COMMAND tst_livemix_logic)
add_test(NAME tst_livemix_resilience COMMAND tst_livemix_resilience)
add_test(NAME tst_livemix_telemetry COMMAND tst_livemix_telemetry)
add_test(NAME tst_livemix_process COMMAND tst_livemix_process)
add_test(NAME tst_livemix_update COMMAND tst_livemix_update)
add_test(NAME tst_livemix_remote_services COMMAND tst_livemix_remote_services)
add_test(NAME tst_livemix_clip_queue COMMAND tst_livemix_clip_queue)
add_test(NAME tst_livemix_ui COMMAND tst_livemix_ui)
