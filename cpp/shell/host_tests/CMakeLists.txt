# C1 桌面（宿主）测试：链接真实的 net_client.cpp（与 Android 同一份实现）。
# Qt 需要 Core + Network：Network 既是被测对象的依赖，也用于测试内置的本地 HTTP 服务。
cmake_minimum_required(VERSION 3.22)
project(C1HostTests LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Network Gui Concurrent Quick)

# ---- Qt 私有头 include 目录（由 Qt 版本动态推导，不硬编码具体版本） ----
# vm_library.cpp 的 QZipReader、ReaderVm 用到的 rhi/qshader.h 位于版本化私有头目录：
#   <prefix>/include/<Module>/<Qt 版本> 与 <prefix>/include/<Module>/<Qt 版本>/<Module>
# 版本取自 find_package 找到的 Qt 模块变量（Qt6Core_VERSION / Qt6Gui_VERSION），
# 前缀优先用 QT6_INSTALL_PREFIX，缺失时从 Qt6_DIR 上溯推导；换任意 >= 6.5 的
# Qt 版本都能配置构建（不再出现 find_package 声明 6.5 却写死 6.12.0 的矛盾）。
if(NOT QT6_INSTALL_PREFIX)
    get_filename_component(QT6_INSTALL_PREFIX "${Qt6_DIR}/../../.." ABSOLUTE)
endif()
if(NOT Qt6Core_VERSION)
    set(Qt6Core_VERSION "${Qt6_VERSION}")
endif()
if(NOT Qt6Gui_VERSION)
    set(Qt6Gui_VERSION "${Qt6_VERSION}")
endif()
if(NOT Qt6Core_VERSION OR NOT Qt6Gui_VERSION)
    message(FATAL_ERROR "无法从 Qt6 目标推导版本号（Qt6Core_VERSION/Qt6Gui_VERSION 为空）")
endif()
set(JM_QT_CORE_PRIVATE_INCLUDES
    "${QT6_INSTALL_PREFIX}/include/QtCore/${Qt6Core_VERSION}"
    "${QT6_INSTALL_PREFIX}/include/QtCore/${Qt6Core_VERSION}/QtCore")
set(JM_QT_GUI_PRIVATE_INCLUDES
    "${QT6_INSTALL_PREFIX}/include/QtGui/${Qt6Gui_VERSION}"
    "${QT6_INSTALL_PREFIX}/include/QtGui/${Qt6Gui_VERSION}/QtGui")
message(STATUS "Qt ${Qt6Core_VERSION}: CorePrivate includes=${JM_QT_CORE_PRIVATE_INCLUDES}")

add_executable(host_test_net_client
    host_test_net_client.cpp
    ../net_client.cpp
    ../net_client.h
    ../net_backend.cpp
    ../net_backend.h
    ../doh_client.cpp
    ../doh_client.h
    ../node_http.cpp
    ../node_http.h
    ../quic/quic_http.cpp
    ../quic/quic_http.h
    ../tls/openssl_tls.cpp
    ../tls/tls_channel.h
    ../ui/proxy_config.cpp
    ../ui/config_lock.cpp
    ../ui/config_lock.h
    ../ui/proxy_config.h
    ../ui/region_code.cpp
    ../ui/region_code.h
    ../ui/data_migrator.cpp
    ../ui/data_migrator.h
    ../ui/session.cpp
    ../ui/session.h
    ../ui/app_paths.cpp
    ../ui/app_paths.h
)
target_include_directories(host_test_net_client PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../ui)
target_link_libraries(host_test_net_client PRIVATE Qt6::Core Qt6::Network)

# 更新包下载 E2E：链接真实 update_checker.cpp，本地 QTcpServer 提供 /pkg、/badsha、
# /trunc、/status0、/cancel 等确定性响应。NodeHttp 是 UpdateChecker 的成员依赖，
# 故一并链接其网络/TLS/分流实现（与 host_test_net_client 同一份源码）。
add_executable(host_test_update
    host_test_update.cpp
    ../update_checker.cpp
    ../update_checker.h
    ../node_http.cpp
    ../node_http.h
    ../net_backend.cpp
    ../net_backend.h
    ../doh_client.cpp
    ../doh_client.h
    ../quic/quic_http.cpp
    ../quic/quic_http.h
    ../tls/openssl_tls.cpp
    ../tls/tls_channel.h
    ../ui/proxy_config.cpp
    ../ui/config_lock.cpp
    ../ui/config_lock.h
    ../ui/proxy_config.h
    ../ui/region_code.cpp
    ../ui/region_code.h
    ../ui/data_migrator.cpp
    ../ui/data_migrator.h
    ../ui/session.cpp
    ../ui/session.h
    ../ui/app_paths.cpp
    ../ui/app_paths.h
)
target_include_directories(host_test_update PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../ui)
target_link_libraries(host_test_update PRIVATE Qt6::Core Qt6::Network Qt6::Gui)

# C3 解密链路：与 Android 同一份 jm_crypto.cpp，向量由 openssl CLI 生成。
add_executable(host_test_jm_crypto
    host_test_jm_crypto.cpp
    ../jm_crypto.cpp
    ../jm_crypto.h
)
target_include_directories(host_test_jm_crypto PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(host_test_jm_crypto PRIVATE Qt6::Core Qt6::Gui)

# C3 真网端到端：同一份 jm_api/net_client/jm_crypto，宿主直接打真实接口。
# 0.90 起 NetClient 还依赖 DoH / 节点直连 / QUIC(桩) / 分流配置，宿主测试必须
# 一起链进来，否则 jm_api.cpp 一编译就跟旧 CMakeLists 的链接列表对不上。
add_executable(host_test_jm_api
    host_test_jm_api.cpp
    ../jm_api.cpp
    ../jm_api.h
    ../jm_crypto.cpp
    ../jm_crypto.h
    ../net_client.cpp
    ../net_client.h
    ../net_backend.cpp
    ../net_backend.h
    ../doh_client.cpp
    ../doh_client.h
    ../node_http.cpp
    ../node_http.h
    ../quic/quic_http.cpp
    ../quic/quic_http.h
    ../tls/openssl_tls.cpp
    ../tls/tls_channel.h
    ../ui/proxy_config.cpp
    ../ui/config_lock.cpp
    ../ui/config_lock.h
    ../ui/proxy_config.h
    ../ui/region_code.cpp
    ../ui/region_code.h
    ../ui/data_migrator.cpp
    ../ui/data_migrator.h
    ../ui/session.cpp
    ../ui/session.h
    ../ui/app_paths.cpp
    ../ui/app_paths.h
)
target_include_directories(host_test_jm_api PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../ui)
target_link_libraries(host_test_jm_api PRIVATE Qt6::Core Qt6::Network Qt6::Gui)

# P0/P1/P2 协议对齐：纯函数断言 + 死端口重试预算 + 可选 --live 真网。
add_executable(host_test_api_parity
    host_test_api_parity.cpp
    ../jm_api.cpp
    ../jm_api.h
    ../jm_crypto.cpp
    ../jm_crypto.h
    ../net_client.cpp
    ../net_client.h
    ../net_backend.cpp
    ../net_backend.h
    ../doh_client.cpp
    ../doh_client.h
    ../node_http.cpp
    ../node_http.h
    ../quic/quic_http.cpp
    ../quic/quic_http.h
    ../tls/openssl_tls.cpp
    ../tls/tls_channel.h
    ../ui/proxy_config.cpp
    ../ui/config_lock.cpp
    ../ui/config_lock.h
    ../ui/proxy_config.h
    ../ui/region_code.cpp
    ../ui/region_code.h
    ../ui/data_migrator.cpp
    ../ui/data_migrator.h
    ../ui/session.cpp
    ../ui/session.h
    ../ui/app_paths.cpp
    ../ui/app_paths.h
)
target_include_directories(host_test_api_parity PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../ui)
target_link_libraries(host_test_api_parity PRIVATE Qt6::Core Qt6::Network Qt6::Gui)

# ---- 内嵌 libwebp（Qt 6.12 不带 qwebp 插件，JM 图片全是 webp） ----
set(JM_WEBP_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../3rdparty/libwebp)
file(GLOB JM_WEBP_SOURCES
    ${JM_WEBP_ROOT}/src/dec/*.c
    ${JM_WEBP_ROOT}/src/dsp/*.c
    ${JM_WEBP_ROOT}/src/utils/*.c
)
list(LENGTH JM_WEBP_SOURCES _n)
message(STATUS "webp sources: ${_n}")
add_library(jmwebp STATIC ${JM_WEBP_SOURCES})
set_target_properties(jmwebp PROPERTIES AUTOMOC OFF)
target_include_directories(jmwebp PUBLIC ${JM_WEBP_ROOT} ${JM_WEBP_ROOT}/src)
target_compile_options(jmwebp PRIVATE -w)

add_executable(host_test_jm_webp
    host_test_jm_webp.cpp
    ../jm_webp.cpp
    ../jm_webp.h
)
target_include_directories(host_test_jm_webp PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(host_test_jm_webp PRIVATE Qt6::Core Qt6::Gui jmwebp)

# DataMigrator：升级迁移 / 备份 / 损坏隔离 / 导出导入（JM_UI_CONFIG 隔离，无网络）。
add_executable(host_test_data_migrator
    host_test_data_migrator.cpp
    ../ui/app_paths.cpp
    ../ui/app_paths.h
    ../ui/data_migrator.cpp
    ../ui/data_migrator.h
    ../ui/session.cpp
    ../ui/session.h
)
target_include_directories(host_test_data_migrator PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../ui)
target_link_libraries(host_test_data_migrator PRIVATE Qt6::Core Qt6::Gui)

# 纯逻辑：SearchHistory / HistoryStore / UiPrefs（JM_UI_CONFIG + Qt test mode 双重隔离）。
add_executable(host_test_qml_core
    host_test_qml_core.cpp
    ../qmlui/core/historystore.cpp
    ../qmlui/core/historystore.h
    ../ui/search_history.cpp
    ../ui/config_lock.cpp
    ../ui/config_lock.h
    ../ui/search_history.h
    ../ui/ui_prefs.cpp
    ../ui/ui_prefs.h
    ../ui/app_paths.cpp
    ../ui/app_paths.h
    ../ui/data_migrator.cpp
    ../ui/data_migrator.h
    ../ui/session.cpp
    ../ui/session.h
)
target_include_directories(host_test_qml_core PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../ui
    ${CMAKE_CURRENT_SOURCE_DIR}/../qmlui/core)
target_link_libraries(host_test_qml_core PRIVATE Qt6::Core Qt6::Gui)

# 账号网页流程 E2E：本地 QTcpServer 按 jm_account.cpp 的真实契约返回
# /signup、/lost、/confirm、/captcha，断言完成信号与错误路径。
add_executable(host_test_account
    host_test_account.cpp
    ../jm_account.cpp
    ../jm_account.h
    ../node_http.cpp
    ../node_http.h
    ../net_backend.cpp
    ../net_backend.h
    ../doh_client.cpp
    ../doh_client.h
    ../quic/quic_http.cpp
    ../quic/quic_http.h
    ../tls/openssl_tls.cpp
    ../tls/tls_channel.h
    ../ui/proxy_config.cpp
    ../ui/config_lock.cpp
    ../ui/config_lock.h
    ../ui/proxy_config.h
    ../ui/region_code.cpp
    ../ui/region_code.h
    ../ui/data_migrator.cpp
    ../ui/data_migrator.h
    ../ui/session.cpp
    ../ui/session.h
    ../ui/app_paths.cpp
    ../ui/app_paths.h
)
target_include_directories(host_test_account PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../ui)
target_link_libraries(host_test_account PRIVATE Qt6::Core Qt6::Network Qt6::Gui)

# SR 插件 / NAS WebDAV 安全测试。
# 注意：host_test_sr_nas.cpp 为了调用 sr_plugin.cpp 匿名命名空间里的 ParseManifest，
# 在测试翻译单元内 #include "../sr_plugin.cpp"；因此这里不能再次列出该源文件。
# nas_store.cpp 的 ParsePropfind / ListDir 是公开实现，按普通源文件链接。
add_executable(host_test_sr_nas
    host_test_sr_nas.cpp
    ../ui/nas_store.cpp
    ../ui/nas_store.h
    ../node_http.cpp
    ../node_http.h
    ../net_backend.cpp
    ../net_backend.h
    ../doh_client.cpp
    ../doh_client.h
    ../quic/quic_http.cpp
    ../quic/quic_http.h
    ../tls/openssl_tls.cpp
    ../tls/tls_channel.h
    ../ui/proxy_config.cpp
    ../ui/config_lock.cpp
    ../ui/config_lock.h
    ../ui/proxy_config.h
    ../ui/region_code.cpp
    ../ui/region_code.h
    ../ui/data_migrator.cpp
    ../ui/data_migrator.h
    ../ui/session.cpp
    ../ui/session.h
    ../ui/app_paths.cpp
    ../ui/app_paths.h
)
target_include_directories(host_test_sr_nas PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../ui)
target_link_libraries(host_test_sr_nas PRIVATE Qt6::Core Qt6::Network Qt6::Gui)

# 下载 E2E：链接真实 download_manager.cpp。本地 QTcpServer 提供 /chapter（经产品
# ParseChapterPayload 解析后走真实 ChapterReady）与 2 张页图；断言落盘字节、暂停/继续、
# 重复入队、LoadPersisted 容错与 <1024B 半截图不计完成。
add_executable(host_test_download
    host_test_download.cpp
    ../jm_api.cpp
    ../jm_api.h
    ../jm_crypto.cpp
    ../jm_crypto.h
    ../jm_webp.cpp
    ../jm_webp.h
    ../net_client.cpp
    ../net_client.h
    ../net_backend.cpp
    ../net_backend.h
    ../doh_client.cpp
    ../doh_client.h
    ../node_http.cpp
    ../node_http.h
    ../quic/quic_http.cpp
    ../quic/quic_http.h
    ../tls/openssl_tls.cpp
    ../tls/tls_channel.h
    ../ui/download_manager.cpp
    ../ui/download_manager.h
    ../ui/path_template.cpp
    ../ui/path_template.h
    ../ui/comicinfo.cpp
    ../ui/comicinfo.h
    ../ui/proxy_config.cpp
    ../ui/config_lock.cpp
    ../ui/config_lock.h
    ../ui/proxy_config.h
    ../ui/region_code.cpp
    ../ui/region_code.h
    ../ui/data_migrator.cpp
    ../ui/data_migrator.h
    ../ui/session.cpp
    ../ui/session.h
    ../ui/app_paths.cpp
    ../ui/app_paths.h
    ../ui/ui_prefs.cpp
    ../ui/ui_prefs.h
)
target_include_directories(host_test_download PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../ui)
target_link_libraries(host_test_download PRIVATE Qt6::Core Qt6::Network Qt6::Gui jmwebp)
# 配置写入锁：<ui.ini>.lock 跨进程/跨线程互斥（QLockFile，tryLock 200ms）。
# 自测：两进程/两线程各写 100 次；锁竞争必须至少失败一次；崩溃遗留锁可回收。
add_executable(host_test_config_lock
    host_test_config_lock.cpp
    ../ui/config_lock.cpp
    ../ui/config_lock.h
    ../ui/ui_prefs.cpp
    ../ui/ui_prefs.h
    ../ui/search_history.cpp
    ../ui/search_history.h
    ../ui/cache_path.cpp
    ../ui/cache_path.h
    ../ui/app_paths.cpp
    ../ui/app_paths.h
    ../ui/data_migrator.cpp
    ../ui/data_migrator.h
    ../ui/session.cpp
    ../ui/session.h
)
target_include_directories(host_test_config_lock PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../ui)
target_link_libraries(host_test_config_lock PRIVATE Qt6::Core)

# ============================================================================
# P0/P1 新功能测试（2026-12-12）
# ============================================================================

# P0-1 分类接口解析：JmApi 的两个 static 解析函数，纯函数、无网络。
# 链接真实 jm_api.cpp（不是替身），依赖与 host_test_jm_api 同一份。
add_executable(test_category_api_parse
    test_category_api_parse.cpp
    ../jm_api.cpp
    ../jm_api.h
    ../jm_crypto.cpp
    ../jm_crypto.h
    ../net_client.cpp
    ../net_client.h
    ../net_backend.cpp
    ../net_backend.h
    ../doh_client.cpp
    ../doh_client.h
    ../node_http.cpp
    ../node_http.h
    ../quic/quic_http.cpp
    ../quic/quic_http.h
    ../tls/openssl_tls.cpp
    ../tls/tls_channel.h
    ../ui/proxy_config.cpp
    ../ui/config_lock.cpp
    ../ui/config_lock.h
    ../ui/proxy_config.h
    ../ui/region_code.cpp
    ../ui/region_code.h
    ../ui/data_migrator.cpp
    ../ui/data_migrator.h
    ../ui/session.cpp
    ../ui/session.h
    ../ui/app_paths.cpp
    ../ui/app_paths.h
)
target_include_directories(test_category_api_parse PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../ui)
target_link_libraries(test_category_api_parse PRIVATE Qt6::Core Qt6::Network Qt6::Gui)

# 登录 HTTP 401 的线路判定：JmApi::IsLineFailure 纯函数，无网络。
# 链接真实 jm_api.cpp，依赖与 host_test_jm_api 同一份。
add_executable(test_login_request
    test_login_request.cpp
    ../jm_api.cpp
    ../jm_api.h
    ../jm_crypto.cpp
    ../jm_crypto.h
    ../net_client.cpp
    ../net_client.h
    ../net_backend.cpp
    ../net_backend.h
    ../doh_client.cpp
    ../doh_client.h
    ../node_http.cpp
    ../node_http.h
    ../quic/quic_http.cpp
    ../quic/quic_http.h
    ../tls/openssl_tls.cpp
    ../tls/tls_channel.h
    ../ui/proxy_config.cpp
    ../ui/config_lock.cpp
    ../ui/config_lock.h
    ../ui/proxy_config.h
    ../ui/region_code.cpp
    ../ui/region_code.h
    ../ui/data_migrator.cpp
    ../ui/data_migrator.h
    ../ui/session.cpp
    ../ui/session.h
    ../ui/app_paths.cpp
    ../ui/app_paths.h
)
target_include_directories(test_login_request PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../ui)
target_link_libraries(test_login_request PRIVATE Qt6::Core Qt6::Network Qt6::Gui)

# P0-7 本地收藏夹：LocalFavoriteStore 纯文件操作，无网络。
add_executable(test_local_favorites
    test_local_favorites.cpp
    ../qmlui/core/localfavoritestore.cpp
    ../qmlui/core/localfavoritestore.h
    ../ui/app_paths.cpp
    ../ui/app_paths.h
)
target_include_directories(test_local_favorites PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../ui
    ${CMAKE_CURRENT_SOURCE_DIR}/../qmlui/core)
target_link_libraries(test_local_favorites PRIVATE Qt6::Core Qt6::Gui)

# P0-1/3/4/5/6：QML ViewModel 层行为测试（不含 ReaderVm，它依赖超分栈）。
# 通过 AppContext 拿到真实 JmApi / JmAccount / PageLoader，直接 emit 它们的
# 信号来驱动 VM（与产品的信号接线完全一致），全程不发任何网络请求。
set(JM_VM_BASE_SOURCES
    ../qmlui/core/appcontext.cpp
    ../qmlui/core/appcontext.h
    ../qmlui/core/comicmodel.cpp
    ../qmlui/core/comicmodel.h
    ../qmlui/core/localfavoritestore.cpp
    ../qmlui/core/localfavoritestore.h
    ../qmlui/core/historystore.cpp
    ../qmlui/core/historystore.h
    ../qmlui/core/theme.cpp
    ../qmlui/core/theme.h
    ../jm_api.cpp
    ../jm_api.h
    ../jm_crypto.cpp
    ../jm_crypto.h
    ../jm_account.cpp
    ../jm_account.h
    ../jm_webp.cpp
    ../jm_webp.h
    ../net_client.cpp
    ../net_client.h
    ../net_backend.cpp
    ../net_backend.h
    ../doh_client.cpp
    ../doh_client.h
    ../node_http.cpp
    ../node_http.h
    ../quic/quic_http.cpp
    ../quic/quic_http.h
    ../tls/openssl_tls.cpp
    ../tls/tls_channel.h
    ../update_checker.cpp
    ../update_checker.h
    ../ui/app_font.cpp
    ../ui/app_font.h
    ../ui/app_paths.cpp
    ../ui/app_paths.h
    ../ui/cache_path.cpp
    ../ui/cache_path.h
    ../ui/config_lock.cpp
    ../ui/config_lock.h
    ../ui/cover_art.cpp
    ../ui/cover_art.h
    ../ui/cover_cache.cpp
    ../ui/cover_cache.h
    ../ui/cover_provider.cpp
    ../ui/cover_provider.h
    ../ui/data_migrator.cpp
    ../ui/data_migrator.h
    ../ui/download_manager.cpp
    ../ui/download_manager.h
    ../ui/node_tester.cpp
    ../ui/node_tester.h
    ../ui/node_bench_pool.cpp
    ../ui/node_bench_pool.h
    ../ui/page_loader.cpp
    ../ui/page_loader.h
    ../ui/proxy_config.cpp
    ../ui/proxy_config.h
    ../ui/region_code.cpp
    ../ui/region_code.h
    ../ui/search_history.cpp
    ../ui/search_history.h
    ../ui/session.cpp
    ../ui/session.h
    ../ui/ui_log.cpp
    ../ui/ui_log.h
    ../ui/ui_prefs.cpp
    ../ui/ui_prefs.h
    # ---- P2/P3 新增模块 ----
    ../qmlui/core/hidewords.cpp
    ../qmlui/core/hidewords.h
    ../ui/path_template.cpp
    ../ui/path_template.h
    ../ui/comicinfo.cpp
    ../ui/comicinfo.h
    ../ui/cache_manager.cpp
    ../ui/cache_manager.h
    ../ui/ua_pool.cpp
    ../ui/ua_pool.h
    ../ui/account_store.cpp
    ../ui/account_store.h
    ../ui/single_instance.cpp
    ../ui/single_instance.h
    ../ui/saf_picker.cpp
    ../ui/saf_picker.h
    ../ui/convert_queue.cpp
    ../ui/convert_queue.h
)
set(JM_VM_INCLUDE_DIRS
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../ui
    ${CMAKE_CURRENT_SOURCE_DIR}/../qmlui/core
    # vm_library.cpp 用 QZipReader（QtCore 私有头）做本地库 zip 导入
    ${JM_QT_CORE_PRIVATE_INCLUDES}
)

add_executable(test_qml_viewmodels
    test_qml_viewmodels.cpp
    ${JM_VM_BASE_SOURCES}
    ../qmlui/core/vm_accountops.cpp
    ../qmlui/core/vm_accountops.h
    ../qmlui/core/vm_app.cpp
    ../qmlui/core/vm_app.h
    ../qmlui/core/vm_batchadd.cpp
    ../qmlui/core/vm_batchadd.h
    ../qmlui/core/vm_category.cpp
    ../qmlui/core/vm_category.h
    ../qmlui/core/vm_comments.cpp
    ../qmlui/core/vm_comments.h
    ../qmlui/core/vm_library.cpp
    ../qmlui/core/vm_library.h
    ../qmlui/core/vm_mycomments.cpp
    ../qmlui/core/vm_mycomments.h
    ../qmlui/core/vm_search.cpp
    ../qmlui/core/vm_search.h
    ../qmlui/core/vm_settings.cpp
    ../qmlui/core/vm_settings.h
    ../qmlui/core/vm_downloads.cpp
    ../qmlui/core/vm_downloads.h
    ../qmlui/core/vm_detail.cpp
    ../qmlui/core/vm_detail.h
    ../qmlui/core/vm_proxy.cpp
    ../qmlui/core/vm_proxy.h
)
target_include_directories(test_qml_viewmodels PRIVATE ${JM_VM_INCLUDE_DIRS})
target_link_libraries(test_qml_viewmodels PRIVATE
    Qt6::Core Qt6::Network Qt6::Gui Qt6::Concurrent Qt6::Quick jmwebp)

# P0-8 + P1-11/13/14：ReaderVm 行为测试。ReaderVm 构造时会调 SrEngine::CanAttempt，
# 因此必须把超分栈（sr_engine / sr_plugin / vk/*）一并链接，与 qmlui 目标同口径。
add_executable(test_reader_vm
    test_reader_vm.cpp
    ${JM_VM_BASE_SOURCES}
    ../qmlui/core/vm_reader.cpp
    ../qmlui/core/vm_reader.h
    ../sr_engine.cpp
    ../sr_engine.h
    ../sr_plugin.cpp
    ../sr_plugin.h
    ../vk/vk_api.h
    ../vk/vk_device.h
    ../vk/vk_onnx.h
    ../vk/sr_graph.h
    ../vk/vk_api.cpp
    ../vk/vk_device.cpp
    ../vk/vk_onnx.cpp
    ../vk/sr_graph.cpp
    ../vk/sr_vk.h
    ../vk/sr_vk.cpp
)
target_include_directories(test_reader_vm PRIVATE
    ${JM_VM_INCLUDE_DIRS}
    ${CMAKE_CURRENT_SOURCE_DIR}/../3rdparty/onnxruntime/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../3rdparty/vulkan/include
    ${JM_QT_GUI_PRIVATE_INCLUDES})
target_compile_definitions(test_reader_vm PRIVATE VK_NO_PROTOTYPES=1)
target_link_libraries(test_reader_vm PRIVATE
    Qt6::Core Qt6::Network Qt6::Gui Qt6::Concurrent Qt6::Quick jmwebp)
if (WIN32)
    target_link_libraries(test_reader_vm PRIVATE psapi)
endif()

# 批量超分（目录扫描 + 本地图片导入 + 状态机）：BatchSrVm 依赖超分栈与下载根，
# 链接口径与 test_reader_vm 相同。
add_executable(test_batch_sr
    test_batch_sr.cpp
    ${JM_VM_BASE_SOURCES}
    ../qmlui/core/vm_batchsr.cpp
    ../qmlui/core/vm_batchsr.h
    ../sr_engine.cpp
    ../sr_engine.h
    ../sr_plugin.cpp
    ../sr_plugin.h
    ../vk/vk_api.h
    ../vk/vk_device.h
    ../vk/vk_onnx.h
    ../vk/sr_graph.h
    ../vk/vk_api.cpp
    ../vk/vk_device.cpp
    ../vk/vk_onnx.cpp
    ../vk/sr_graph.cpp
    ../vk/sr_vk.h
    ../vk/sr_vk.cpp
)
target_include_directories(test_batch_sr PRIVATE
    ${JM_VM_INCLUDE_DIRS}
    ${CMAKE_CURRENT_SOURCE_DIR}/../3rdparty/onnxruntime/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../3rdparty/vulkan/include
    ${JM_QT_GUI_PRIVATE_INCLUDES})
target_compile_definitions(test_batch_sr PRIVATE VK_NO_PROTOTYPES=1)
target_link_libraries(test_batch_sr PRIVATE
    Qt6::Core Qt6::Network Qt6::Gui Qt6::Concurrent Qt6::Quick jmwebp)
if (WIN32)
    target_link_libraries(test_batch_sr PRIVATE psapi)
endif()

# Vulkan 超分路径实测：真的建实例/设备/arena、真的跑 compute pipeline、真的做推理，
# 并与 ORT CPU 逐像素对比。着色器走 JM_VK_SHADER_DIR（qsb 产物目录），不依赖 qrc。
add_executable(test_sr_vulkan
    test_sr_vulkan.cpp
    ../sr_engine.cpp
    ../sr_engine.h
    ../sr_plugin.cpp
    ../sr_plugin.h
    ../vk/vk_api.h
    ../vk/vk_device.h
    ../vk/vk_onnx.h
    ../vk/sr_graph.h
    ../vk/vk_api.cpp
    ../vk/vk_device.cpp
    ../vk/vk_onnx.cpp
    ../vk/sr_graph.cpp
    ../vk/sr_vk.h
    ../vk/sr_vk.cpp
    ../ui/app_paths.cpp
    ../ui/app_paths.h
)
target_include_directories(test_sr_vulkan PRIVATE
    ${JM_VM_INCLUDE_DIRS}
    ${CMAKE_CURRENT_SOURCE_DIR}/../3rdparty/onnxruntime/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../3rdparty/vulkan/include
    ${JM_QT_GUI_PRIVATE_INCLUDES})
target_compile_definitions(test_sr_vulkan PRIVATE VK_NO_PROTOTYPES=1)
target_link_libraries(test_sr_vulkan PRIVATE
    Qt6::Core Qt6::Network Qt6::Gui Qt6::Concurrent Qt6::Quick)
if (WIN32)
    target_link_libraries(test_sr_vulkan PRIVATE psapi)
endif()