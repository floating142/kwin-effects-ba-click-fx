# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.20)

project(kwin-effects-ba-click-fx VERSION 1.0.7 LANGUAGES CXX)

# 普通源码构建默认不编译测试；CI 和开发者可用 -DBUILD_TESTING=ON 显式启用。
option(BUILD_TESTING "Build the test suite" OFF)
option(BA_CLICK_FX_BUILD_GPU_TESTS "Build the optional offscreen GPU regression suite" OFF)

file(GLOB BA_CLICK_FX_SHADER_FILES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/shader/*.vert"
    "${CMAKE_CURRENT_SOURCE_DIR}/shader/*.frag"
    "${CMAKE_CURRENT_SOURCE_DIR}/shader/*.glsl"
)

# 根据源文件内容生成可复现的构建标识。install-local.sh 可通过 /Effects.debug
# 查询该值，以判断 KWin 当前加载的插件是否与本次构建一致。相同源码始终生成相同
# 标识，不依赖编译日期或时间。
file(GLOB_RECURSE BA_CLICK_FX_BUILD_ID_FILES CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_SOURCE_DIR}/src/*.h"
    "${CMAKE_SOURCE_DIR}/src/*.h.in"
    "${CMAKE_SOURCE_DIR}/assets/*"
    "${CMAKE_SOURCE_DIR}/config/*.cpp"
    "${CMAKE_SOURCE_DIR}/config/*.h"
    "${CMAKE_SOURCE_DIR}/config/*.ui"
    "${CMAKE_SOURCE_DIR}/src/metadata.json"
    "${CMAKE_SOURCE_DIR}/po/*.po"
)
list(APPEND BA_CLICK_FX_BUILD_ID_FILES ${BA_CLICK_FX_SHADER_FILES})
list(SORT BA_CLICK_FX_BUILD_ID_FILES)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${BA_CLICK_FX_BUILD_ID_FILES})
set(BA_CLICK_FX_BUILD_ID_MATERIAL "")
foreach(path IN LISTS BA_CLICK_FX_BUILD_ID_FILES)
    file(SHA256 "${path}" file_hash)
    string(APPEND BA_CLICK_FX_BUILD_ID_MATERIAL "${file_hash}")
endforeach()
string(SHA256 BA_CLICK_FX_BUILD_ID_FULL "${BA_CLICK_FX_BUILD_ID_MATERIAL}")
string(SUBSTRING "${BA_CLICK_FX_BUILD_ID_FULL}" 0 12 BA_CLICK_FX_BUILD_ID)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

# 项目直接使用 ECM 的安装目录变量和 CMake 模块，因此显式加载 ECM 并设置模块路径。
find_package(ECM 6.22.0 REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)
include(FeatureSummary)

# KWin::kwin 的接口依赖包含 Qt6::DBus、Qt6::Quick 和 Qt6::Widgets，而
# KWinConfig.cmake 不会加载其中全部组件，因此需在查找 KWin 前显式加载。
find_package(Qt6 6.10 REQUIRED COMPONENTS Core Gui DBus Quick Widgets)
# KCMUtils 为配置模块提供 KCModule 基类和 ki18n_wrap_ui。
find_package(KF6 6.22 REQUIRED COMPONENTS Config CoreAddons I18n KCMUtils Service WindowSystem)

find_package(KWin 6.6 REQUIRED)
file(CONFIGURE OUTPUT kwin-build-version.txt CONTENT "${KWin_VERSION}\n" @ONLY)

# EffectPluginFactory 的接口标识包含 KWin 版本，升级 KWin 后必须重新编译插件。
# 配置阶段输出目标版本，供文档与安装脚本核对。
message(STATUS "针对 KWin ${KWin_VERSION} 构建（升级 KWin 后需重新编译本插件）")
message(STATUS "BA Click FX build id: ${BA_CLICK_FX_BUILD_ID}")

# Bundle the shaders and their includes with each renderer that uses them.
function(ba_click_fx_add_shaders target)
    qt_add_resources(${target} "ba_click_fx_shaders"
        PREFIX "/kwin/effects/ba-click-fx/shader"
        BASE "${PROJECT_SOURCE_DIR}/shader"
        FILES ${BA_CLICK_FX_SHADER_FILES}
    )
endfunction()

add_subdirectory(src)
add_subdirectory(config)
ki18n_install(po)

include(CTest)
if(BUILD_TESTING)
    find_package(Qt6 6.10 REQUIRED COMPONENTS Test)
    add_subdirectory(tests)
endif()

feature_summary(WHAT ALL FATAL_ON_MISSING_REQUIRED_PACKAGES)
