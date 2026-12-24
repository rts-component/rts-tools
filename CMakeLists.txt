cmake_minimum_required(VERSION 3.19)
project(rts-tools VERSION 0.3.4 LANGUAGES CXX)

# 发行版的 Qt 插件本身没有 RPATH，Qt 部署脚本里 CMake 内置的 RPATH_SET 写不进去，
# Linux 上要用 patchelf（构建机需安装，必须在 find_package 之前设置）
if(UNIX AND NOT APPLE)
    set(QT_DEPLOY_USE_PATCHELF ON)
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Widgets SerialPort Network LinguistTools)

qt_standard_project_setup()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 统一的警告级别；新代码不应引入新警告
function(rts_enable_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
endfunction()

# 两个可执行文件共用的代码：本地管道协议、端点清单、数据目录
add_library(rts-common STATIC
    common/dialog.h
    common/jsonstore.cpp
    common/jsonstore.h
    common/plotpaths.h
    common/plotprotocol.cpp
    common/plotprotocol.h
    common/translation.cpp
    common/translation.h
    common/plotendpoints.cpp
    common/plotendpoints.h
    common/jlinkdevicelist.cpp
    common/jlinkdevicelist.h
    common/jlinkpaths.cpp
    common/jlinkpaths.h
)
target_include_directories(rts-common PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(rts-common PUBLIC Qt::Core Qt::Gui)
rts_enable_warnings(rts-common)

# Watcher 在线监视与 Mapper 的 ELF/DWARF 解析；单元测试也链接它
add_library(rts-watcher STATIC
    watcher/watcher.cpp
    watcher/watcher.h
    watcher/dwarf.cpp
    watcher/dwarf.h
    watcher/elf32.cpp
    watcher/elf32.h
)
target_include_directories(rts-watcher PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(rts-watcher PUBLIC Qt::Core Qt::Network rts-common PRIVATE rts-flasher-cli)
rts_enable_warnings(rts-watcher)

# Flasher 的纯标准 C++ 烧录核心（FLM/固件解析、GDB 协议、探针服务器、算法执行）。
# 不依赖 Qt；界面版、Flasher_cli 和单元测试共用。
add_library(rts-flasher-cli STATIC
    flasher/cli/elf32.cpp
    flasher/cli/elf32.h
    flasher/cli/flmfile.cpp
    flasher/cli/flmfile.h
    flasher/cli/firmwareimage.cpp
    flasher/cli/firmwareimage.h
    flasher/cli/probe.h
    flasher/cli/process.cpp
    flasher/cli/process.h
    flasher/cli/gdbremoteprobe.cpp
    flasher/cli/gdbremoteprobe.h
    flasher/cli/probeserver.cpp
    flasher/cli/probeserver.h
    flasher/cli/timing.h
    flasher/cli/flashalgo.cpp
    flasher/cli/flashalgo.h
    flasher/cli/flasher.cpp
    flasher/cli/flasher.h
)
target_include_directories(rts-flasher-cli PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
if(WIN32)
    target_link_libraries(rts-flasher-cli PUBLIC ws2_32 advapi32)
endif()
rts_enable_warnings(rts-flasher-cli)

add_executable(Flasher_cli
    flasher/cli/main.cpp
)
target_link_libraries(Flasher_cli PRIVATE rts-flasher-cli)
target_compile_definitions(Flasher_cli PRIVATE RTS_TOOLS_VERSION="${PROJECT_VERSION}")
rts_enable_warnings(Flasher_cli)

qt_add_executable(rts-tools
    WIN32 MACOSX_BUNDLE
    app/main.cpp
    app/rttsession.cpp
    app/rttsettingsdialog.cpp
    app/rttsettingsdialog.h
    app/rttsession.h
    app/updatechecker.cpp
    app/updatechecker.h
    app/updatedialog.cpp
    app/updatedialog.h
    app/serialpanel.cpp
    app/serialpanel.h
    app/serialpanel.ui
    app/logfile.cpp
    app/logfile.h
    app/receivelogview.cpp
    app/receivelogview.h
    highlight/highlightrule.cpp
    highlight/highlightrule.h
    highlight/highlightdialog.cpp
    highlight/highlightdialog.h
    unpack/csvparser.cpp
    unpack/csvparser.h
    unpack/unpackconfig.cpp
    unpack/unpackconfig.h
    unpack/protocolparser.cpp
    unpack/protocolparser.h
    unpack/protocoldialog.cpp
    unpack/protocoldialog.h
    unpack/unpackpanel.cpp
    unpack/unpackpanel.h
    unpack/unpackrowlist.cpp
    unpack/unpackrowlist.h
    unpack/unpackgroupdialog.cpp
    unpack/unpackgroupdialog.h
    unpack/unpackicons.h
    pack/packconfig.cpp
    pack/packconfig.h
    pack/packpanel.cpp
    pack/packpanel.h
    pack/packformatsdialog.cpp
    pack/packformatsdialog.h
    flasher/flasherpanel.cpp
    flasher/flasherpanel.h
    flasher/flasherrunner.cpp
    flasher/flasherrunner.h
    watcher/watcherpanel.cpp
    watcher/watcherpanel.h
    watcher/watcherselectdialog.cpp
    watcher/watcherselectdialog.h
    mapper/mapperpanel.cpp
    mapper/mapperpanel.h
    plot/server/plotserver.cpp
    plot/server/plotserver.h
    plot/server/plotlauncher.cpp
    plot/server/plotlauncher.h
)

# Mapper 的纯标准 C++ 分析核心，界面版与命令行版共用。
# 不依赖 Qt，生成的可执行文件也不链接任何 Qt 库，方便单独分发。
add_library(rts-mapper-cli STATIC
    mapper/cli/analysis.cpp
    mapper/cli/analysis.h
    mapper/cli/elf32.cpp
    mapper/cli/elf32.h
    mapper/cli/dwarf.cpp
    mapper/cli/dwarf.h
    mapper/cli/output.cpp
    mapper/cli/output.h
)
target_include_directories(rts-mapper-cli PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
rts_enable_warnings(rts-mapper-cli)

add_executable(mapper_cli
    mapper/cli/main.cpp
)
target_link_libraries(mapper_cli PRIVATE rts-mapper-cli)
target_compile_definitions(mapper_cli PRIVATE RTS_TOOLS_VERSION="${PROJECT_VERSION}")
rts_enable_warnings(mapper_cli)

# 曲线查看器：独立进程（每个系列一个实例），崩溃不影响主程序
qt_add_executable(rts-plot
    WIN32 MACOSX_BUNDLE
    plot/viewer/main_plot.cpp
    plot/viewer/plotclient.cpp
    plot/viewer/plotclient.h
    plot/viewer/sampletable.h
    plot/viewer/plotcanvas.cpp
    plot/viewer/plotcanvas.h
    plot/viewer/plotwindow.cpp
    plot/viewer/plotwindow.h
    plot/viewer/ploticons.h
    plot/viewer/endpointdialog.cpp
    plot/viewer/endpointdialog.h
)

# 资源路径保持 :/theme/images/<name>，与 .ui 样式表里的引用一致
set(rts_tools_images resources/images/chevron-down.png resources/images/rts-tools.png)
set(rts_plot_images resources/images/rts-plot.png)
foreach(image ${rts_tools_images} ${rts_plot_images})
    get_filename_component(image_name ${image} NAME)
    set_source_files_properties(${image} PROPERTIES QT_RESOURCE_ALIAS images/${image_name})
endforeach()

qt_add_resources(rts-tools "theme"
    PREFIX "/theme"
    FILES ${rts_tools_images}
)

qt_add_resources(rts-plot "theme"
    PREFIX "/theme"
    FILES ${rts_plot_images}
)

# Help 页生成 AI Skills 提示词时，把随程序分发的 skill 内容一并嵌入提示词。
qt_add_resources(rts-tools "ai_skills"
    PREFIX "/skills"
    BASE resources/skills
    FILES
        resources/skills/rts-flasher-skill/SKILL.md
        resources/skills/rts-mapper-skill/SKILL.md
)

# Windows 上给 exe 加图标（Linux 用窗口图标 + 安装到 hicolor 图标目录）
if(WIN32)
    configure_file(${CMAKE_CURRENT_SOURCE_DIR}/resources/rts-tools.rc.in
                   ${CMAKE_CURRENT_BINARY_DIR}/rts-tools.rc @ONLY)
    configure_file(${CMAKE_CURRENT_SOURCE_DIR}/resources/rts-plot.rc.in
                   ${CMAKE_CURRENT_BINARY_DIR}/rts-plot.rc @ONLY)
    # 图标文件换了要重新编译资源，否则 exe 里还是旧图标
    set_property(SOURCE ${CMAKE_CURRENT_BINARY_DIR}/rts-tools.rc PROPERTY
                 OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/rts-tools.ico)
    set_property(SOURCE ${CMAKE_CURRENT_BINARY_DIR}/rts-plot.rc PROPERTY
                 OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/rts-plot.ico)
    target_sources(rts-tools PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/rts-tools.rc)
    target_sources(rts-plot PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/rts-plot.rc)
endif()

# uic 生成的 ui_serialpanel.h 会 #include 自定义控件头文件，需要能找到源码目录
target_include_directories(rts-tools PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# 版本号显示在窗口标题上，只在这一处维护
target_compile_definitions(rts-tools PRIVATE RTS_TOOLS_VERSION="${PROJECT_VERSION}")

# 关于对话框里显示编译所基于的提交；配置时取一次，不在 git 仓库里（如源码包）则留空。
# 工作区有未提交改动时加 -dirty 后缀
find_package(Git QUIET)
set(RTS_GIT_SHA "")
if(GIT_FOUND)
    execute_process(
        COMMAND ${GIT_EXECUTABLE} rev-parse --short=10 HEAD
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        OUTPUT_VARIABLE RTS_GIT_SHA
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET)
    if(RTS_GIT_SHA)
        execute_process(
            COMMAND ${GIT_EXECUTABLE} status --porcelain --untracked-files=no
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            OUTPUT_VARIABLE rts_git_status
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
        if(rts_git_status)
            string(APPEND RTS_GIT_SHA "-dirty")
        endif()
    endif()
endif()
target_compile_definitions(rts-tools PRIVATE RTS_TOOLS_GIT_SHA="${RTS_GIT_SHA}")

qt_add_translations(
    TARGETS rts-tools
    TS_FILES resources/rts-tools_zh_CN.ts
)
qt_add_translations(
    TARGETS rts-plot
    TS_FILES resources/rts-plot_zh_CN.ts
)

target_link_libraries(rts-tools
    PRIVATE
        rts-watcher
        rts-flasher-cli
        rts-mapper-cli
        Qt::Core
        Qt::Widgets
        Qt::SerialPort
        Qt::Network
        rts-common
)

target_link_libraries(rts-plot
    PRIVATE
        Qt::Core
        Qt::Widgets
        Qt::Network
        rts-common
)

rts_enable_warnings(rts-tools)
rts_enable_warnings(rts-plot)

# 单元测试：ctest 或 cmake --build build --target test
option(RTS_BUILD_TESTS "Build unit tests" ON)
if(RTS_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(UNIX AND NOT APPLE)
    # Linux：整体装到 /opt/rts-tools（含打包进来的 Qt），再在 /usr/bin 放符号链接
    # 只在用户没有指定前缀时才改默认值，--prefix / -DCMAKE_INSTALL_PREFIX 仍然生效
    if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
        set(CMAKE_INSTALL_PREFIX /opt/rts-tools CACHE PATH "" FORCE)
    endif()
    # 部署脚本是在「安装后」的可执行文件上解析依赖的，那时 $ORIGIN/../lib 还是空的，
    # 会退回系统里同名的 Qt（版本可能不符，CI 上甚至没有）。安装时先指向构建用的 Qt，
    # 部署完再把 RPATH 改回 $ORIGIN/../lib。
    set(qt_lib_dir "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_LIBS}")
    set_target_properties(rts-tools rts-plot PROPERTIES
        INSTALL_RPATH "${qt_lib_dir}"
        BUILD_WITH_INSTALL_RPATH OFF)
endif()

install(TARGETS rts-tools rts-plot mapper_cli Flasher_cli
    BUNDLE  DESTINATION .
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
)

# 桌面环境的启动器图标
if(UNIX AND NOT APPLE)
    install(FILES resources/images/rts-tools.png resources/images/rts-plot.png
            DESTINATION /usr/share/icons/hicolor/256x256/apps)
    install(FILES resources/desktop/rts-tools.desktop resources/desktop/rts-plot.desktop
            DESTINATION /usr/share/applications)
    # 安装时把 Skill 里的 CLI 可执行文件占位符替换成本机安装路径
    install(CODE "
        foreach(skill rts-flasher-skill rts-mapper-skill)
            file(READ \"${CMAKE_CURRENT_SOURCE_DIR}/resources/skills/\${skill}/SKILL.md\" skill_content)
            string(REPLACE \"{{FLASHER_CLI_EXECUTABLE}}\"
                           \"${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}/Flasher_cli\"
                           skill_content \"\${skill_content}\")
            string(REPLACE \"{{RTS_MAPPER_EXECUTABLE}}\"
                           \"${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}/mapper_cli\"
                           skill_content \"\${skill_content}\")
            file(MAKE_DIRECTORY \"\$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/share/rts-tools/skills/\${skill}\")
            file(WRITE \"\$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/share/rts-tools/skills/\${skill}/SKILL.md\" \"\${skill_content}\")
        endforeach()
    ")
    # 随包分发的 Qt 是 LGPLv3，许可证与声明必须一起装进安装目录
    install(FILES LICENSE THIRD-PARTY-NOTICES.md
                  LICENSES/LGPL-3.0.txt LICENSES/GPL-3.0.txt
            DESTINATION share/doc/rts-tools)
    install(CODE "
        file(MAKE_DIRECTORY \"\$ENV{DESTDIR}/usr/bin\")
        foreach(app rts-tools rts-plot mapper_cli Flasher_cli)
            file(CREATE_LINK ${CMAKE_INSTALL_PREFIX}/bin/\${app} \"\$ENV{DESTDIR}/usr/bin/\${app}\" SYMBOLIC)
        endforeach()
    ")
endif()

# 把 Qt 库和插件拷进安装目录，目标机器无需另装 Qt
if(UNIX AND NOT APPLE)
    # Qt 标准部署：把 Qt 库和插件拷进安装目录，并把插件的 RPATH 改成指向自带的 lib。
    # 发行版的 Qt 插件本身没有 RPATH，CMake 内置的 RPATH_SET 写不进去，需要构建机装 patchelf。
    # 这些插件桌面用不到，其中 egldeviceintegrations 没有 RPATH 会让脚本报错。
    # 只有 Qt 6.10 起才有 EXCLUDE_PLUGIN_TYPES 参数，更早的版本只能装默认集合
    # （官方 Qt 二进制自带 RPATH，不筛也能正常部署）。
    if(Qt6Core_VERSION VERSION_GREATER_EQUAL 6.10)
        set(plugin_exclude_args "
    EXCLUDE_PLUGIN_TYPES
        egldeviceintegrations designer kf6 sqldrivers printsupport platformthemes generic
        networkinformation wayland-decoration-client wayland-graphics-integration-client
        wayland-graphics-integration-server wayland-shell-integration")
    else()
        set(plugin_exclude_args "")
    endif()
    qt_generate_deploy_script(
        TARGET rts-tools
        OUTPUT_SCRIPT deploy_script
        CONTENT "
qt_deploy_runtime_dependencies(
    EXECUTABLE \"\\\${QT_DEPLOY_PREFIX}/bin/rts-tools\"
    ADDITIONAL_EXECUTABLES \"\\\${QT_DEPLOY_PREFIX}/bin/rts-plot\"
    LIB_DIR lib
    PLUGINS_DIR plugins${plugin_exclude_args}
    POST_INCLUDE_REGEXES \"/(libQt6|libicu|libdouble-conversion|libb2|libpcre2|libmd4c)\"
    POST_EXCLUDE_REGEXES \"^/\"
)
file(WRITE \"\\\${QT_DEPLOY_PREFIX}/bin/qt.conf\" \"[Paths]\\\\nPrefix = ..\\\\nPlugins = plugins\\\\nLibraries = lib\\\\n\")
")
else()
    qt_generate_deploy_app_script(
        TARGET rts-tools
        OUTPUT_SCRIPT deploy_script
        NO_UNSUPPORTED_PLATFORM_ERROR
    )
endif()
install(SCRIPT ${deploy_script})

if(UNIX AND NOT APPLE)
    # 部署完成，把安装版本的 RPATH 从构建用 Qt 改回自带的 lib（$ORIGIN 更短，RPATH_CHANGE 能就地改写）
    install(CODE "
        foreach(app rts-tools rts-plot)
            file(RPATH_CHANGE
                FILE \"\$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}/\${app}\"
                OLD_RPATH \"${qt_lib_dir}\"
                NEW_RPATH \"\$ORIGIN/../lib\")
        endforeach()
    ")
endif()

# deb 打包：cmake --build build --target package（需 -DCMAKE_BUILD_TYPE=Release）
set(CPACK_GENERATOR "DEB")
set(CPACK_PACKAGE_NAME "rts-tools")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_CONTACT "vaelin.zheng@gmail.com")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "RTS serial tools with curve viewer")
set(CPACK_PACKAGING_INSTALL_PREFIX "/opt/rts-tools")
set(CPACK_DEBIAN_PACKAGE_SECTION "utils")
# Qt 已自带；其余系统库依赖由 dpkg-shlibdeps 自动计算（自带的 lib 目录要告诉它，免得被当成缺失）
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS_PRIVATE_DIRS "${CMAKE_INSTALL_PREFIX}/lib")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
include(CPack)
