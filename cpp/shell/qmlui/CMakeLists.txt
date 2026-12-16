# 新页面层（QML）—— 与旧 ui/ 目标共用同一批内核源码，但不链接 Qt Widgets。
#
# 内核（复用，不改行为）：
#   jm_api / jm_crypto / jm_account / net_client / net_backend / node_http / doh_client
#   tls / quic / update_checker / sr_engine / sr_plugin / vk/* / jm_webp / frame_probe
#   ui/ 下的 app_paths / cache_path / data_migrator / ui_prefs / search_history
#   cover_art / cover_cache / cover_provider / page_loader / download_manager
#   proxy_config / node_tester / node_bench_pool / region_code / session / ui_log
#   log_export / nas_store / sr_bench / app_font
#
# 页面层（全新）：core/ 下的 ViewModel + qml/ 下的 QML 模块 JmUi。
cmake_minimum_required(VERSION 3.22)
project(JmComicQml VERSION 1.01 LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC OFF)
set(CMAKE_INCLUDE_CURRENT_DIR ON)

find_package(Qt6 6.12 REQUIRED COMPONENTS Core Gui Network Quick QuickControls2 Concurrent
             ShaderTools LinguistTools Widgets)

# 私有头 include 目录按 Qt 版本动态推导（不硬编码 6.12.0）：
# QShader / QZipReader 位于 <prefix>/include/<Module>/<Qt 版本>[/<Module>]。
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

qt_standard_project_setup(I18N_SOURCE_LANGUAGE zh_CN I18N_TRANSLATED_LANGUAGES en_US)

# QTP0001 必须置 NEW：否则 QML 模块落在 :/JmUi，而引擎内建的资源导入路径是
# :/qt/qml —— 桌面靠构建目录里的 qmldir 碰巧能解析，Android 上 APK 里没有那个目录，
# 启动会直接报 "Module \"JmUi\" contains no type named \"Main\"" 并退出（真机已复现）。
qt_policy(SET QTP0001 NEW)

set(JM_SHELL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(JM_UI_DIR "${JM_SHELL_DIR}/ui")

set(JM_KERNEL_SOURCES
    "${JM_SHELL_DIR}/jm_api.cpp"
    "${JM_SHELL_DIR}/jm_crypto.cpp"
    "${JM_SHELL_DIR}/jm_account.cpp"
    "${JM_SHELL_DIR}/net_client.cpp"
    "${JM_SHELL_DIR}/net_backend.cpp"
    "${JM_SHELL_DIR}/node_http.cpp"
    "${JM_SHELL_DIR}/doh_client.cpp"
    "${JM_SHELL_DIR}/tls/openssl_tls.cpp"
    "${JM_SHELL_DIR}/tls/tls_channel.h"
    "${JM_SHELL_DIR}/quic/quic_http.cpp"
    "${JM_SHELL_DIR}/quic/quic_http.h"
    "${JM_SHELL_DIR}/update_checker.cpp"
    "${JM_SHELL_DIR}/update_checker.h"
    "${JM_SHELL_DIR}/sr_engine.cpp"
    "${JM_SHELL_DIR}/sr_engine.h"
    "${JM_SHELL_DIR}/sr_plugin.cpp"
    "${JM_SHELL_DIR}/sr_plugin.h"
    "${JM_SHELL_DIR}/jm_webp.cpp"
    "${JM_SHELL_DIR}/frame_probe.cpp"
    "${JM_SHELL_DIR}/vk/vk_api.h"
    "${JM_SHELL_DIR}/vk/vk_device.h"
    "${JM_SHELL_DIR}/vk/vk_onnx.h"
    "${JM_SHELL_DIR}/vk/sr_graph.h"
    "${JM_SHELL_DIR}/vk/vk_api.cpp"
    "${JM_SHELL_DIR}/vk/vk_device.cpp"
    "${JM_SHELL_DIR}/vk/vk_onnx.cpp"
    "${JM_SHELL_DIR}/vk/sr_graph.cpp"
    "${JM_SHELL_DIR}/vk/sr_vk.h"
    "${JM_SHELL_DIR}/vk/sr_vk.cpp"
    "${JM_UI_DIR}/app_paths.cpp"
    "${JM_UI_DIR}/cache_path.cpp"
    "${JM_UI_DIR}/data_migrator.cpp"
    "${JM_UI_DIR}/ui_prefs.cpp"
    "${JM_UI_DIR}/search_history.cpp"
    "${JM_UI_DIR}/config_lock.cpp"
    "${JM_UI_DIR}/config_lock.h"
    "${JM_UI_DIR}/cover_art.cpp"
    "${JM_UI_DIR}/cover_art.h"
    "${JM_UI_DIR}/cover_cache.cpp"
    "${JM_UI_DIR}/cover_provider.cpp"
    "${JM_UI_DIR}/page_loader.cpp"
    "${JM_UI_DIR}/download_manager.cpp"
    "${JM_UI_DIR}/proxy_config.cpp"
    "${JM_UI_DIR}/node_tester.cpp"
    "${JM_UI_DIR}/node_bench_pool.cpp"
    "${JM_UI_DIR}/node_bench_pool.h"
    "${JM_UI_DIR}/region_code.cpp"
    "${JM_UI_DIR}/session.cpp"
    "${JM_UI_DIR}/ui_log.cpp"
    "${JM_UI_DIR}/log_export.cpp"
    "${JM_UI_DIR}/nas_store.cpp"
    "${JM_UI_DIR}/sr_bench.cpp"
    "${JM_UI_DIR}/app_font.cpp"
    "${JM_UI_DIR}/models.h"
    # ---- P2/P3 新增内核模块 ----
    "${JM_UI_DIR}/path_template.cpp"
    "${JM_UI_DIR}/comicinfo.cpp"
    "${JM_UI_DIR}/cache_manager.cpp"
    "${JM_UI_DIR}/ua_pool.cpp"
    "${JM_UI_DIR}/account_store.cpp"
    "${JM_UI_DIR}/single_instance.cpp"
    "${JM_UI_DIR}/saf_picker.cpp"
    "${JM_UI_DIR}/convert_queue.cpp"
)

# 系统托盘（QSystemTrayIcon 属于 Qt Widgets）：Android 上没有托盘，不编也不链。
if (NOT ANDROID)
    list(APPEND JM_KERNEL_SOURCES
        "${JM_UI_DIR}/tray_icon.cpp"
        "${JM_UI_DIR}/tray_icon.h")
endif()

# core/ 下的 ViewModel 自动收集：新增 VM 不需要改 CMake。
# 必须用相对路径（qt_add_qml_module 的资源路径要求），所以先 glob 再转相对。
file(GLOB _jm_core_abs CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/core/*.cpp"
                                          "${CMAKE_CURRENT_SOURCE_DIR}/core/*.h")
set(JM_QMLUI_SOURCES main.cpp)
foreach(_f IN LISTS _jm_core_abs)
    file(RELATIVE_PATH _r "${CMAKE_CURRENT_SOURCE_DIR}" "${_f}")
    list(APPEND JM_QMLUI_SOURCES "${_r}")
endforeach()

qt_add_executable(jmcomic_qml ${JM_QMLUI_SOURCES} ${JM_KERNEL_SOURCES})

# 回归用最小阅读图片：无仓库/Android APK 环境下 seedReaderImages 从资源复制。
set(JM_REGRESS_TESTDATA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../docs/testdata/http")
if (EXISTS "${JM_REGRESS_TESTDATA_DIR}/001.png")
    qt_add_resources(jmcomic_qml "regress_testdata"
        PREFIX "/regress-testdata"
        BASE "${JM_REGRESS_TESTDATA_DIR}"
        FILES
            "${JM_REGRESS_TESTDATA_DIR}/001.png"
            "${JM_REGRESS_TESTDATA_DIR}/002.png"
            "${JM_REGRESS_TESTDATA_DIR}/003.png"
    )
endif()

# i18n：中文是源语言，英文 catalogs 由 lrelease 编译为 .qm 并默认嵌入
# :/i18n 资源前缀（Qt 6.12 的 qt_add_translations 默认行为）。运行时由
# main.cpp 用 QTranslator 按 ui.ini 的 ui/language 加载，切换语言后
# QQmlEngine::retranslate() 重新求值全部 qsTr() 绑定。
qt_add_translations(jmcomic_qml
    TS_FILES "${CMAKE_CURRENT_SOURCE_DIR}/translations/jmcomic_en_US.ts"
    LUPDATE_OPTIONS -no-obsolete
)

# QML 分三个模块：根模块（外壳 + 路由）、组件、页面。
# 用 CONFIGURE_DEPENDS 自动收集，新增页面/组件不需要改 CMake。
# file(GLOB) 返回绝对路径，而 qt_add_qml_module 要求资源路径可相对化，
# 所以统一转成相对当前源目录的路径。
function(jm_collect_qml out dir)
    file(GLOB _abs CONFIGURE_DEPENDS "${dir}/*.qml")
    set(_rel "")
    foreach(_f IN LISTS _abs)
        file(RELATIVE_PATH _r "${CMAKE_CURRENT_SOURCE_DIR}" "${_f}")
        list(APPEND _rel "${_r}")
    endforeach()
    set(${out} "${_rel}" PARENT_SCOPE)
endfunction()

jm_collect_qml(JM_QML_ROOT "qml")
jm_collect_qml(JM_QML_COMPONENTS "qml/components")
jm_collect_qml(JM_QML_PAGES "qml/pages")
jm_collect_qml(JM_QML_REGRESS "qml/regress")

# 单例：Nav（跳转意图）与 Toasts（消息队列）必须全局唯一。
foreach(_singleton qml/Nav.qml qml/Toasts.qml)
    if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_singleton}")
        set_source_files_properties(${_singleton} PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
    endif()
endforeach()

# 全部 QML 放在同一个模块 JmUi 里：一个 target 只能有一个 qmltypes，
# 拆成多个模块会撞 "already has a qmltypes file set"。
# 组件 / 页面按目录组织，类型名全局唯一即可。
qt_add_qml_module(jmcomic_qml
    URI JmUi
    VERSION 1.0
    QML_FILES ${JM_QML_ROOT} ${JM_QML_COMPONENTS} ${JM_QML_PAGES} ${JM_QML_REGRESS}
)

target_include_directories(jmcomic_qml PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${JM_UI_DIR}"
    "${JM_SHELL_DIR}"
    "${JM_SHELL_DIR}/3rdparty/onnxruntime/include"
)

# QShader（QtGui 内部头 rhi/qshader.h）：解析 qsb 容器取 SPIR-V，需要显式补版本化私有 include。
# QZipReader（QtCore 内部头 qzipreader_p.h）：本地库导入 zip 用，同样要补版本化私有 include。
target_include_directories(jmcomic_qml PRIVATE
    ${JM_QT_GUI_PRIVATE_INCLUDES}
    ${JM_QT_CORE_PRIVATE_INCLUDES})

# ---------------------------------------------------------------- Vulkan 计算后端
if (ANDROID)
    target_compile_definitions(jmcomic_qml PRIVATE VK_USE_PLATFORM_ANDROID_KHR=1 VK_NO_PROTOTYPES=1)
else()
    target_include_directories(jmcomic_qml PRIVATE
        "${JM_SHELL_DIR}/3rdparty/vulkan/include")
    target_compile_definitions(jmcomic_qml PRIVATE VK_NO_PROTOTYPES=1)
endif()

get_filename_component(_qt_bin_dir "${Qt6_DIR}/../../../bin" ABSOLUTE)
# qsb 是宿主工具：交叉编译（Android）时 Qt6_DIR 指向 android kit，那里没有 qsb，
# 必须去 QT_HOST_PATH 的 bin 找。
set(_jm_qsb_hints "${_qt_bin_dir}")
if (QT_HOST_PATH)
    list(PREPEND _jm_qsb_hints "${QT_HOST_PATH}/bin")
endif()
find_program(JM_QSB NAMES qsb qsb.exe HINTS ${_jm_qsb_hints} REQUIRED)
set(JM_VK_SHADER_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/vkshaders")
file(MAKE_DIRECTORY "${JM_VK_SHADER_DIR}")
set(JM_VK_QSB_FILES "")
foreach(_sh probe pcdump conv convw deconv act eltwise copy d2s pad reduce resize)
    set(_src "${JM_SHELL_DIR}/vk/shaders/${_sh}.comp")
    if (EXISTS "${_src}")
        set(_out "${JM_VK_SHADER_DIR}/${_sh}.qsb")
        add_custom_command(
            OUTPUT "${_out}"
            COMMAND "${JM_QSB}" --glsl 450 -o "${_out}" "${_src}"
            DEPENDS "${_src}"
            COMMENT "qsb ${_sh}.comp -> ${_sh}.qsb"
            VERBATIM)
        list(APPEND JM_VK_QSB_FILES "${_out}")
        set(_out16 "${JM_VK_SHADER_DIR}/${_sh}_fp16.qsb")
        add_custom_command(
            OUTPUT "${_out16}"
            COMMAND "${JM_QSB}" --glsl 450 -D USE_FP16=1 -o "${_out16}" "${_src}"
            DEPENDS "${_src}"
            COMMENT "qsb ${_sh}.comp (fp16) -> ${_sh}_fp16.qsb"
            VERBATIM)
        list(APPEND JM_VK_QSB_FILES "${_out16}")
    endif()
endforeach()
if (JM_VK_QSB_FILES)
    set_source_files_properties(${JM_VK_QSB_FILES} PROPERTIES GENERATED TRUE)
    qt_add_resources(jmcomic_qml "vkshaders"
        PREFIX "/vkshader"
        BASE "${JM_VK_SHADER_DIR}"
        FILES ${JM_VK_QSB_FILES})
endif()

# ---------------------------------------------------------------- WebP 解码
set(JM_WEBP_DIR "${JM_SHELL_DIR}/3rdparty/libwebp")
file(GLOB JM_WEBP_SOURCES
    "${JM_WEBP_DIR}/src/dec/*.c"
    "${JM_WEBP_DIR}/src/dsp/*.c"
    "${JM_WEBP_DIR}/src/utils/*.c")
add_library(jmwebp_qml STATIC ${JM_WEBP_SOURCES})
target_include_directories(jmwebp_qml PUBLIC "${JM_WEBP_DIR}" "${JM_WEBP_DIR}/src")
if (NOT MSVC)
    target_compile_options(jmwebp_qml PRIVATE -w)
endif()

target_link_libraries(jmcomic_qml PRIVATE
    Qt6::Core Qt6::Gui Qt6::Network Qt6::Quick Qt6::QuickControls2 Qt6::Concurrent jmwebp_qml)
if (NOT ANDROID)
    # 只为 QSystemTrayIcon（托盘）；界面本身仍然是纯 QML。
    target_link_libraries(jmcomic_qml PRIVATE Qt6::Widgets)
endif()
if (WIN32)
    target_link_libraries(jmcomic_qml PRIVATE psapi)
endif()

# ---------------------------------------------------------------- 超分运行时与模型
set(JM_ORT_DIR "${JM_SHELL_DIR}/3rdparty/onnxruntime/win-x64"
    CACHE PATH "onnxruntime.dll 所在目录（Windows）")
set(JM_SR_MODELS_SRC "${JM_SHELL_DIR}/../../python/android/sr_qnn/models"
    CACHE PATH "随包的超分模型目录（*.onnx）")
option(JM_BUNDLE_SR_MODELS "Bundle SR models into the Android APK assets" ON)

if (JM_BUNDLE_SR_MODELS)
    file(GLOB JM_SR_MODEL_FILES CONFIGURE_DEPENDS "${JM_SR_MODELS_SRC}/*.onnx")
else()
    set(JM_SR_MODEL_FILES "")
endif()
list(FILTER JM_SR_MODEL_FILES EXCLUDE REGEX "_q16")
if (JM_SR_MODEL_FILES)
    list(SORT JM_SR_MODEL_FILES)
endif()

if (ANDROID AND JM_SR_MODEL_FILES)
    set(_sr_dest "${CMAKE_BINARY_DIR}/android-build/assets/sr_models")
    set(_sr_stamp "${CMAKE_BINARY_DIR}/sr_models.stamp")
    add_custom_command(
        OUTPUT "${_sr_stamp}"
        COMMAND ${CMAKE_COMMAND} -E remove_directory "${_sr_dest}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_sr_dest}"
        COMMAND ${CMAKE_COMMAND} -E copy ${JM_SR_MODEL_FILES} "${_sr_dest}"
        COMMAND ${CMAKE_COMMAND} -E touch "${_sr_stamp}"
        DEPENDS ${JM_SR_MODEL_FILES}
        COMMENT "stage sr_models for ${ANDROID_ABI}")
    add_custom_target(jm_sr_models_qml ALL DEPENDS "${_sr_stamp}")
    add_dependencies(jmcomic_qml jm_sr_models_qml)
endif()

if(WIN32 AND EXISTS "${JM_ORT_DIR}/onnxruntime.dll")
    add_custom_command(TARGET jmcomic_qml POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${JM_ORT_DIR}/onnxruntime.dll" "$<TARGET_FILE_DIR:jmcomic_qml>/onnxruntime.dll"
        COMMENT "copy onnxruntime.dll next to jmcomic_qml")
endif()
if(WIN32 AND JM_SR_MODEL_FILES)
    add_custom_command(TARGET jmcomic_qml POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:jmcomic_qml>/sr_models"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${JM_SR_MODEL_FILES}
                "$<TARGET_FILE_DIR:jmcomic_qml>/sr_models"
        COMMENT "copy sr_models next to jmcomic_qml")
endif()

# ---------------------------------------------------------------- 资源
# CA bundle（可选）：Android 没有 OpenSSL 认得的默认 CA 文件。
set(JM_CA_BUNDLE_FILE "${CMAKE_BINARY_DIR}/generated/cacert.pem")
if (EXISTS "${JM_CA_BUNDLE_FILE}")
    qt_add_resources(jmcomic_qml "tls_ca"
        PREFIX "/tls"
        BASE "${CMAKE_BINARY_DIR}/generated"
        FILES "${JM_CA_BUNDLE_FILE}")
endif()

# 超分清单：离线也能列出可下载的模型包 / 运行时 / 后端插件。
foreach(_manifest sr_models_manifest sr_runtime_manifest sr_backend_manifest)
    set(_path "${JM_SHELL_DIR}/../../python/src/config/${_manifest}.json")
    if (EXISTS "${_path}")
        qt_add_resources(jmcomic_qml "${_manifest}"
            PREFIX "/sr"
            BASE "${JM_SHELL_DIR}/../../python/src/config"
            FILES "${_path}")
    else()
        message(WARNING "QML UI: 找不到清单 ${_path}")
    endif()
endforeach()

if (MSVC)
    target_compile_options(jmcomic_qml PRIVATE /utf-8)
endif()
if (WIN32)
    set_target_properties(jmcomic_qml PROPERTIES WIN32_EXECUTABLE OFF)
endif()

# ---------------------------------------------------------------- QUIC / HTTP3 + ECH
# 与 ui/CMakeLists.txt 同一套三态开关与符号自检，行为保持一致。
set(JM_WITH_QUIC "AUTO" CACHE STRING "Build HTTP/3 over QUIC: AUTO | ON | OFF")
set_property(CACHE JM_WITH_QUIC PROPERTY STRINGS AUTO ON OFF)
set(JM_QUIC_ROOT "" CACHE PATH "ngtcp2/nghttp3 install prefix (include + lib)")
set(JM_OPENSSL41_ROOT "" CACHE PATH "OpenSSL 4.x root")

if (ANDROID)
    set(JM_OPENSSL41_SHARED "${JM_OPENSSL41_ROOT}/lib/libssl.so")
    set(JM_OPENSSL41_CRYPTO "${JM_OPENSSL41_ROOT}/lib/libcrypto.so")
else()
    set(JM_OPENSSL41_SHARED "${JM_OPENSSL41_ROOT}/lib/libssl.dll.a")
    set(JM_OPENSSL41_CRYPTO "${JM_OPENSSL41_ROOT}/lib/libcrypto.dll.a")
endif()

set(JM_QUIC_DEPS_READY FALSE)
if (JM_QUIC_ROOT AND JM_OPENSSL41_ROOT
    AND EXISTS "${JM_QUIC_ROOT}/lib/libngtcp2.a"
    AND EXISTS "${JM_QUIC_ROOT}/lib/libngtcp2_crypto_ossl.a"
    AND EXISTS "${JM_QUIC_ROOT}/lib/libnghttp3.a"
    AND EXISTS "${JM_OPENSSL41_SHARED}")
    set(JM_QUIC_DEPS_READY TRUE)
endif()

if (JM_WITH_QUIC STREQUAL "AUTO")
    set(_jm_quic "${JM_QUIC_DEPS_READY}")
elseif (JM_WITH_QUIC)
    set(_jm_quic TRUE)
else()
    set(_jm_quic FALSE)
endif()

if (_jm_quic AND NOT JM_QUIC_DEPS_READY)
    message(FATAL_ERROR
        "JM_WITH_QUIC=${JM_WITH_QUIC}，但依赖不完整：\n"
        "  JM_QUIC_ROOT      = ${JM_QUIC_ROOT}\n"
        "  JM_OPENSSL41_ROOT = ${JM_OPENSSL41_ROOT}")
endif()

if (_jm_quic)
    set(JM_NM "")
    get_filename_component(_jm_toolbin "${CMAKE_C_COMPILER}" DIRECTORY)
    foreach(_cand "${_jm_toolbin}/llvm-nm.exe" "${_jm_toolbin}/llvm-nm")
        if (EXISTS "${_cand}")
            set(JM_NM "${_cand}")
            break()
        endif()
    endforeach()
    if (NOT JM_NM)
        find_program(JM_NM NAMES llvm-nm nm)
    endif()

    function(jm_nm_has out lib mode sym)
        if (JM_NM)
            execute_process(COMMAND "${JM_NM}" ${mode} --defined-only "${lib}"
                            OUTPUT_VARIABLE _out ERROR_QUIET RESULT_VARIABLE _rc)
            if (NOT _rc EQUAL 0)
                set(${out} FALSE PARENT_SCOPE)
                return()
            endif()
            string(FIND "${_out}" "${sym}" _pos)
        else()
            file(STRINGS "${lib}" _hit REGEX "${sym}")
            if (_hit)
                set(_pos 0)
            else()
                set(_pos -1)
            endif()
        endif()
        if (_pos EQUAL -1)
            set(${out} FALSE PARENT_SCOPE)
        else()
            set(${out} TRUE PARENT_SCOPE)
        endif()
    endfunction()

    set(_jm_missing "")
    foreach(_sym SSL_set1_ech_config_list SSL_ech_set1_server_names
                 SSL_set_quic_tls_cbs SSL_set_quic_tls_early_data_enabled)
        jm_nm_has(_has "${JM_OPENSSL41_SHARED}" -D "${_sym}")
        if (NOT _has)
            list(APPEND _jm_missing "${_sym}")
        endif()
    endforeach()
    jm_nm_has(_has_ossl "${JM_QUIC_ROOT}/lib/libngtcp2_crypto_ossl.a" -g
              ngtcp2_crypto_ossl_configure_client_session)
    if (NOT _has_ossl)
        list(APPEND _jm_missing "ngtcp2_crypto_ossl_configure_client_session")
    endif()
    if (_jm_missing)
        string(REPLACE ";" "\n    " _jm_missing_text "${_jm_missing}")
        message(FATAL_ERROR
            "QUIC/ECH 依赖自检失败，以下符号缺失：\n    ${_jm_missing_text}\n"
            "  OpenSSL: ${JM_OPENSSL41_SHARED}\n"
            "  ngtcp2 : ${JM_QUIC_ROOT}/lib/libngtcp2_crypto_ossl.a")
    endif()

    target_compile_definitions(jmcomic_qml PRIVATE
        JM_WITH_QUIC=1 NGTCP2_STATICLIB=1 NGHTTP3_STATICLIB=1)
    target_include_directories(jmcomic_qml PRIVATE
        "${JM_QUIC_ROOT}/include"
        "${JM_OPENSSL41_ROOT}/include")

    set(JM_QUIC_STATIC_LIBS
        "${JM_QUIC_ROOT}/lib/libngtcp2.a"
        "${JM_QUIC_ROOT}/lib/libngtcp2_crypto_ossl.a"
        "${JM_QUIC_ROOT}/lib/libnghttp3.a")

    if (ANDROID)
        target_link_libraries(jmcomic_qml PRIVATE
            ${JM_QUIC_STATIC_LIBS} "${JM_OPENSSL41_SHARED}" "${JM_OPENSSL41_CRYPTO}" log)

        set(_jm_stage "${CMAKE_CURRENT_BINARY_DIR}/staging")
        file(MAKE_DIRECTORY "${_jm_stage}")
        file(COPY_FILE "${JM_OPENSSL41_SHARED}" "${_jm_stage}/libssl_3.so")
        file(COPY_FILE "${JM_OPENSSL41_CRYPTO}" "${_jm_stage}/libcrypto_3.so")
        file(REMOVE "${_jm_stage}/libssl.so" "${_jm_stage}/libcrypto.so")
        get_filename_component(_jm_qt_kit "${Qt6_DIR}/../../.." ABSOLUTE)
        set(_jm_tls_plugin
            "${_jm_qt_kit}/plugins/tls/libplugins_tls_qopensslbackend_${ANDROID_ABI}.so")
        if (NOT EXISTS "${_jm_tls_plugin}")
            message(FATAL_ERROR "Qt TLS plugin not found: ${_jm_tls_plugin}")
        endif()
        set(_jm_extra_keep "")
        foreach (_jm_e IN LISTS UI_ANDROID_EXTRA_LIBS)
            if (_jm_e MATCHES "/staging/lib(ssl|crypto)\\.so$")
                continue()
            endif()
            list(APPEND _jm_extra_keep "${_jm_e}")
        endforeach()
        foreach (_jm_e IN ITEMS
                "${_jm_stage}/libssl_3.so"
                "${_jm_stage}/libcrypto_3.so"
                "${_jm_tls_plugin}"
                "${JM_OPENSSL41_SHARED}"
                "${JM_OPENSSL41_CRYPTO}")
            list(FIND _jm_extra_keep "${_jm_e}" _jm_e_idx)
            if (_jm_e_idx EQUAL -1)
                list(APPEND _jm_extra_keep "${_jm_e}")
            endif()
        endforeach()
        set(UI_ANDROID_EXTRA_LIBS "${_jm_extra_keep}"
            CACHE STRING "androiddeployqt extra .so files (semicolon separated)" FORCE)
        message(STATUS "QML UI: HTTP/3 over QUIC + ECH enabled for Android ${ANDROID_ABI}")
    else()
        target_link_libraries(jmcomic_qml PRIVATE
            ${JM_QUIC_STATIC_LIBS} "${JM_OPENSSL41_SHARED}" "${JM_OPENSSL41_CRYPTO}" ws2_32)
        add_custom_command(TARGET jmcomic_qml POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${JM_OPENSSL41_ROOT}/bin/libssl-4-x64.dll"
                "${JM_OPENSSL41_ROOT}/bin/libcrypto-4-x64.dll"
                "$<TARGET_FILE_DIR:jmcomic_qml>"
            COMMENT "Copying OpenSSL 4.x runtime DLLs")
        message(STATUS "QML UI: HTTP/3 over QUIC + ECH enabled (${JM_QUIC_ROOT})")
    endif()
else()
    message(STATUS "QML UI: QUIC/HTTP3 disabled (JM_WITH_QUIC=${JM_WITH_QUIC})")
endif()

# ---------------------------------------------------------------- Android 打包
if (ANDROID)
    set(UI_ANDROID_EXTRA_LIBS "" CACHE STRING "androiddeployqt 额外打包的 .so（分号分隔）")

    math(EXPR JM_ANDROID_VERSION_CODE
         "${PROJECT_VERSION_MAJOR} * 100 + ${PROJECT_VERSION_MINOR}")
    set_target_properties(jmcomic_qml PROPERTIES
        QT_ANDROID_PACKAGE_NAME "org.jmcomic.ui"
        QT_ANDROID_MIN_SDK_VERSION 34
        QT_ANDROID_TARGET_SDK_VERSION 34
        QT_ANDROID_VERSION_CODE ${JM_ANDROID_VERSION_CODE}
        QT_ANDROID_VERSION_NAME "${PROJECT_VERSION}"
    )
    # 设置页缓存/下载目录用 SAF 树选择器定位到共享存储后，需要「所有文件访问」
    # 才能按本机路径写盘（Android 11+ scoped storage）。
    qt_add_android_permission(jmcomic_qml NAME android.permission.MANAGE_EXTERNAL_STORAGE)
    if (UI_ANDROID_EXTRA_LIBS)
        set_target_properties(jmcomic_qml PROPERTIES
            QT_ANDROID_EXTRA_LIBS "${UI_ANDROID_EXTRA_LIBS}")
    endif()

    set(JM_ORT_ANDROID_DIR "" CACHE PATH "Android libonnxruntime.so 所在目录")
    if (EXISTS "${JM_ORT_ANDROID_DIR}/libonnxruntime.so")
        set_property(TARGET jmcomic_qml APPEND PROPERTY QT_ANDROID_EXTRA_LIBS
            "${JM_ORT_ANDROID_DIR}/libonnxruntime.so")
    else()
        message(WARNING "QML UI: 没有 Android libonnxruntime.so，这一版 APK 的超分不可用。")
    endif()
endif()
