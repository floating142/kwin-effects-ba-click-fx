#!/usr/bin/env bash
# 配置、构建、测试，并对发布包执行不修改系统状态的完整性检查。

set -euo pipefail

src_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${src_dir}"
build_dir="${1:-build/verify}"
if [[ $# -gt 0 ]]; then
  shift
fi

required_files=(
  LICENSE README.md README.en.md CMakeLists.txt
  docs/README.md docs/architecture.md docs/testing.md docs/roadmap.md
  docs/store-description.zh-CN.md docs/store-description.en.md
  po/zh_CN/kwin_ba_click_fx_config.po
  po/zh_TW/kwin_ba_click_fx_config.po
  src/metadata.json src/effect/baclickfxeffect.cpp src/effect/baclickfxeffect.h
  src/kwinversionstamp.h.in src/org.kde.ba-click-fx.desktop
  src/effect/kwincompat.cpp src/effect/kwincompat.h
  src/input/frameclock.h src/unity/trailpoints.h src/unity/emission.h src/unity/lineribbon.h src/unity/billboard.h
  tests/native/billboard_oracle.cpp
  tests/native/distance_oracle.cpp tests/native/trail_mesh_oracle.cpp
  tests/fixtures/unity-trail-mesh-native.json
  tests/native/birth_oracle.cpp tests/fixtures/unity-birth-native.json
  tests/native/native_oracle.h tests/native/trail_points_oracle.cpp
  tests/fixtures/unity-trail-points-native.json
  src/input/mousebuttonutils.h
  src/input/applicationfilter.cpp src/input/applicationfilter.h
  src/render/gpurenderer.cpp src/render/gpurenderer.h src/particles/clickinstance.cpp src/particles/clickinstance.h
  src/render/gputexture.cpp src/render/gputexture.h
  src/particles/trailstream.cpp src/particles/trailstream.h src/particles/curveutils.cpp src/particles/curveutils.h
  src/effect/diagnostics.cpp src/effect/diagnostics.h src/render/damageutils.cpp src/render/damageutils.h
  src/render/bloomutils.cpp src/render/bloomutils.h
  src/particles/subsystems.cpp src/particles/subsystems.h
  src/render/meshprofiles.cpp src/render/meshprofiles.h
  src/particles/curvedata.h src/particles/touchparams.h
  src/unity/random.h src/unity/initial.h src/unity/shape.h src/unity/circle.h
  src/unity/gradient.h src/unity/curve.h src/unity/uv.h src/unity/rotation.h
  src/unity/motion.h src/unity/retirement.h src/unity/timing.h
  scripts/import-unity-touch.py scripts/verify-unity-native.py docs/unity-parity.md
  tests/fixtures/unity-touch.json tests/fixtures/unity-gradient-native.json
  tests/fixtures/unity-rotation-native.json tests/native/rotation_oracle.cpp
  tests/fixtures/unity-motion-native.json
  config/CMakeLists.txt config/baclickfxconfig.cpp config/baclickfxconfig.h
  config/baclickfxconfig.ui tests/CMakeLists.txt tests/logic_tests.cpp tests/gpu_tests.cpp tests/config_tests.cpp
  assets/Cylinder002.obj
  assets/FX_TEX_Triangle_02_1.png assets/FX_TEX_Trail_03.png
  assets/FX_TEX_Grad_Ring3.png assets/FX_TEX_Circle_01.png
  shader/particle.vert shader/transfer.glsl
  shader/additive.frag shader/alphablend_add.frag
  shader/bloom_downsample.frag shader/bloom_prefilter.frag
  shader/bloom_upsample.frag shader/composite.frag shader/dissolve.frag
  install-local.sh uninstall-local.sh test-nested.sh
  scripts/kwin-abi.sh scripts/rebuild-on-login.sh
  scripts/ci-environment-report.sh scripts/make-release.sh scripts/verify-release.sh
)

failed=0

if ! command -v rg >/dev/null 2>&1; then
  echo "缺少命令: rg (ripgrep)" >&2
  echo "Missing command: rg (ripgrep)" >&2
  exit 1
fi

for path in "${required_files[@]}"; do
  if [[ ! -s "${path}" ]]; then
    echo "缺少或为空: ${path}" >&2
    failed=1
  fi
done

cmake_version="$(sed -nE 's/^project\([^)]* VERSION ([0-9.]+).*/\1/p' CMakeLists.txt)"
metadata_version="$(sed -nE 's/.*"Version": "([0-9.]+)".*/\1/p' src/metadata.json)"
if [[ -z "${cmake_version}" || "${cmake_version}" != "${metadata_version}" ]]; then
  echo "版本不一致: CMake=${cmake_version:-missing} metadata=${metadata_version:-missing}" >&2
  failed=1
fi

if ! rg -q 'diagnostics\.cpp' src/CMakeLists.txt; then
  echo "src/effect/diagnostics.cpp 未加入构建目标" >&2
  failed=1
fi
if ! rg -q 'damageutils\.cpp' src/CMakeLists.txt; then
  echo "src/render/damageutils.cpp 未加入构建目标" >&2
  failed=1
fi
if ! rg -q 'add_subdirectory\(tests\)' CMakeLists.txt; then
  echo "测试目录未加入顶层构建" >&2
  failed=1
fi
if ! rg -q 'install\(DIRECTORY .*assets/' src/CMakeLists.txt; then
  echo "资源目录未加入安装规则" >&2
  failed=1
fi
if ! rg -q 'ba_click_fx_add_shaders\(kwin4_effect_ba_click_fx\)' src/CMakeLists.txt; then
  echo "着色器未加入插件构建目标" >&2
  failed=1
fi
if ! rg -q 'transfer\.glsl' shader/*.frag; then
  echo "没有着色器引用 transfer.glsl" >&2
  failed=1
fi
if git -C "${src_dir}" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
  if ! git -C "${src_dir}" --no-pager diff --check; then
    failed=1
  fi
else
  echo "==> 跳过 Git 差异检查（当前目录不是 Git 工作树）"
  echo "==> Skip Git diff check (not a Git worktree)"
fi

if [[ "${failed}" -ne 0 ]]; then
  echo "release verification failed" >&2
  exit 1
fi

echo "==> 配置测试构建: ${build_dir}"
# Prefer Ninja when available. Minimal Debian/Ubuntu CI containers commonly
# install Ninja but not GNU Make, while CMake otherwise defaults to Unix Makefiles.
cmake_generator_args=()
if command -v ninja >/dev/null 2>&1; then
  cmake_generator_args=(-G Ninja)
fi
cmake -S . -B "${build_dir}" "${cmake_generator_args[@]}" \
  -DBUILD_TESTING=ON -DBA_CLICK_FX_BUILD_GPU_TESTS=OFF "$@"

echo "==> 构建"
cmake --build "${build_dir}" -j"${JOBS:-2}"

echo "==> 运行测试"
ctest --test-dir "${build_dir}" --output-on-failure

if [[ -f "${build_dir}/cmake_install.cmake"
      && ( ! -e "${build_dir}/install_manifest.txt" || -w "${build_dir}/install_manifest.txt" ) ]]; then
  echo "==> 临时安装检查"
  stage_dir="$(mktemp -d)"
  trap 'rm -rf "${stage_dir}"' EXIT
  install_build_dir="${stage_dir}/build"
  cp -a "${build_dir}" "${install_build_dir}"
  DESTDIR="${stage_dir}/root" cmake --install "${install_build_dir}" >/dev/null
  installed_names=(
    kwin4_effect_ba_click_fx.so kwin_ba_click_fx_config.so org.kde.ba-click-fx.desktop
    Cylinder002.obj FX_TEX_Circle_01.png FX_TEX_Grad_Ring3.png
    FX_TEX_Trail_03.png FX_TEX_Triangle_02_1.png
    kwin_ba_click_fx_config.mo
  )
  for name in "${installed_names[@]}"; do
    if ! find "${stage_dir}/root" -type f -name "${name}" -print -quit | rg -q .; then
      echo "临时安装缺少: ${name}" >&2
      failed=1
    fi
  done
  config_test="${build_dir}/bin/ba_click_fx_config_tests"
  # Gettext ignores LANGUAGE under the C/POSIX locales, including C.UTF-8.
  config_test_locale="$(locale -a | awk 'tolower($0) ~ /^[a-z]+_[a-z]+\.utf-?8$/ && !found {print; found=1}')"
  if [[ -x "${config_test}" && -n "${config_test_locale}" ]]; then
    config_module="$(find "${stage_dir}/root" -type f -name kwin_ba_click_fx_config.so -print -quit)"
    if [[ -n "${config_module}" ]]; then
      for language in zh_CN zh_TW; do
        stale_catalog="${stage_dir}/old-data/locale/${language}/LC_MESSAGES"
        mkdir -p "${stale_catalog}"
        msgfmt -o "${stale_catalog}/kwin_ba_click_fx_config.mo" - <<'PO'
msgid ""
msgstr "Content-Type: text/plain; charset=UTF-8\n"

msgid "Enable trail"
msgstr "Legacy catalog"
PO
        if ! LC_ALL="${config_test_locale}" LANGUAGE="${language}" XDG_DATA_HOME="${stage_dir}/old-data" \
            XDG_DATA_DIRS="${stage_dir}/old-data" BA_CLICK_FX_TEST_INSTALLED_KCM="${config_module}" \
            dbus-run-session -- "${config_test}" installedTranslations; then
          failed=1
        fi
      done
    fi
  elif [[ -x "${config_test}" ]]; then
    echo "跳过并存翻译检查（需要一个非 C 的 UTF-8 locale）。"
  fi
  if ! rg -q "KWin_VERSION:.*${KWin_VERSION:-}" "${build_dir}/CMakeCache.txt" 2>/dev/null; then
    : # KWin 版本变量未必写入缓存，精确版本由插件 diagnostics 验证。
  fi
else
  echo "构建目录不可写，无法执行临时安装检查" >&2
  failed=1
fi

if [[ "${failed}" -ne 0 ]]; then
  echo "release verification failed" >&2
  exit 1
fi

echo "release verification passed version=${cmake_version} files=${#required_files[@]}"
