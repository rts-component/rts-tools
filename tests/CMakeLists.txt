find_package(Qt6 REQUIRED COMPONENTS Test)

# 纯逻辑单元测试：不依赖界面，offscreen 也能跑
function(rts_add_test name)
    qt_add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE Qt::Core Qt::Gui Qt::Test rts-common)
    target_include_directories(${name} PRIVATE ${PROJECT_SOURCE_DIR})
    rts_enable_warnings(${name})
    add_test(NAME ${name} COMMAND ${name})
endfunction()

rts_add_test(test_plotprotocol test_plotprotocol.cpp)
rts_add_test(test_csvparser test_csvparser.cpp ${PROJECT_SOURCE_DIR}/unpack/csvparser.cpp)
rts_add_test(test_unpackconfig test_unpackconfig.cpp ${PROJECT_SOURCE_DIR}/unpack/unpackconfig.cpp
    ${PROJECT_SOURCE_DIR}/unpack/protocolparser.cpp)
rts_add_test(test_protocolparser test_protocolparser.cpp ${PROJECT_SOURCE_DIR}/unpack/protocolparser.cpp)

# 集成测试：PlotServer 与 PlotClient 在同一进程里通过真实的本地管道通信
qt_add_executable(test_plotroundtrip
    test_plotroundtrip.cpp
    ${PROJECT_SOURCE_DIR}/plot/server/plotserver.cpp
    ${PROJECT_SOURCE_DIR}/plot/server/plotserver.h
    ${PROJECT_SOURCE_DIR}/plot/viewer/plotclient.cpp
    ${PROJECT_SOURCE_DIR}/plot/viewer/plotclient.h
)
target_link_libraries(test_plotroundtrip PRIVATE Qt::Core Qt::Gui Qt::Network Qt::Test rts-common)
target_include_directories(test_plotroundtrip PRIVATE ${PROJECT_SOURCE_DIR})
rts_enable_warnings(test_plotroundtrip)
add_test(NAME test_plotroundtrip COMMAND test_plotroundtrip)

# 暂停画面冻结的回归测试（需要 QApplication，CI 里用 offscreen）
qt_add_executable(test_plotcanvas
    test_plotcanvas.cpp
    ${PROJECT_SOURCE_DIR}/plot/server/plotserver.cpp
    ${PROJECT_SOURCE_DIR}/plot/server/plotserver.h
    ${PROJECT_SOURCE_DIR}/plot/viewer/plotclient.cpp
    ${PROJECT_SOURCE_DIR}/plot/viewer/plotclient.h
    ${PROJECT_SOURCE_DIR}/plot/viewer/plotcanvas.cpp
    ${PROJECT_SOURCE_DIR}/plot/viewer/plotcanvas.h
)
target_link_libraries(test_plotcanvas PRIVATE Qt::Core Qt::Gui Qt::Widgets Qt::Network Qt::Test rts-common)
target_include_directories(test_plotcanvas PRIVATE ${PROJECT_SOURCE_DIR})
rts_enable_warnings(test_plotcanvas)
add_test(NAME test_plotcanvas COMMAND test_plotcanvas)
set_tests_properties(test_plotcanvas PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# 解包行列表：增删行保留已有值、命中测试（需要 QApplication，offscreen）
qt_add_executable(test_unpackrowlist
    test_unpackrowlist.cpp
    ${PROJECT_SOURCE_DIR}/unpack/unpackrowlist.cpp
    ${PROJECT_SOURCE_DIR}/unpack/unpackrowlist.h
    ${PROJECT_SOURCE_DIR}/unpack/unpackconfig.cpp
    ${PROJECT_SOURCE_DIR}/unpack/protocolparser.cpp
    ${PROJECT_SOURCE_DIR}/unpack/csvparser.cpp
)
target_link_libraries(test_unpackrowlist PRIVATE Qt::Core Qt::Gui Qt::Widgets Qt::Test rts-common)
target_include_directories(test_unpackrowlist PRIVATE ${PROJECT_SOURCE_DIR})
rts_enable_warnings(test_unpackrowlist)
add_test(NAME test_unpackrowlist COMMAND test_unpackrowlist)
set_tests_properties(test_unpackrowlist PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# 版本比较与 Release 解析（不发网络请求）
qt_add_executable(test_updatechecker
    test_updatechecker.cpp
    ${PROJECT_SOURCE_DIR}/app/updatechecker.cpp
    ${PROJECT_SOURCE_DIR}/app/updatechecker.h
)
target_link_libraries(test_updatechecker PRIVATE Qt::Core Qt::Network Qt::Test)
target_include_directories(test_updatechecker PRIVATE ${PROJECT_SOURCE_DIR})
rts_enable_warnings(test_updatechecker)
add_test(NAME test_updatechecker COMMAND test_updatechecker)

# ARM Flash：FLM/固件解析、算法执行（假探针）、GDB 远程协议（本机假服务端）
function(rts_add_flash_test name)
    qt_add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE Qt::Core Qt::Network Qt::Test rts-flash)
    target_include_directories(${name} PRIVATE ${PROJECT_SOURCE_DIR})
    rts_enable_warnings(${name})
    add_test(NAME ${name} COMMAND ${name})
endfunction()

rts_add_test(test_jlinkdevicelist test_jlinkdevicelist.cpp)
rts_add_flash_test(test_flmfile test_flmfile.cpp)
rts_add_flash_test(test_armdebug test_armdebug.cpp)
rts_add_flash_test(test_flashalgo test_flashalgo.cpp)
rts_add_flash_test(test_gdbremoteprobe test_gdbremoteprobe.cpp)
rts_add_flash_test(test_buildanalysis test_buildanalysis.cpp)

# 命令行版 ARM Memory Analyzer 的纯标准 C++ 分析核心（测试本身也不依赖 Qt）
add_executable(test_mem_analyzer_cli test_mem_analyzer_cli.cpp)
target_link_libraries(test_mem_analyzer_cli PRIVATE rts-analyzer-cli)
target_include_directories(test_mem_analyzer_cli PRIVATE ${PROJECT_SOURCE_DIR})
rts_enable_warnings(test_mem_analyzer_cli)
add_test(NAME test_mem_analyzer_cli COMMAND test_mem_analyzer_cli)
