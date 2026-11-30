# CZT 能谱分析 C 库交付说明

交付版本为 1.1.0，内容是一套不依赖 Qt 的 C 语言静态库与共享库，外加刻度、反卷积、核素识别三个功能模块、一套端到端对标数据与一个 Qt5 图形界面。1.1.0 相对 1.0.0 增加了拟合样点只读查询、峰形函数导出和图形界面示例，已有结构体布局与函数签名未改动。另有单头文件与单源文件形式，接收方把两个文件加入工程即可编译，不必构建库。库接收的输入始终是道址数组与 count 数组，输出为刻度矩阵、峰表、反卷积谱与核素列表。文内记录编译与接入方法、接口契约、内存归属、默认参数、对标结论以及尚未实现的部分。

Python 流水线仍保留在项目根目录，C 库是独立实现，不读取 Python 的 JSON、npy 与 csv 产物。`tests/data` 下的纯文本谱由 `tools/export_inputs.py` 从 Python 产物导出，仅用于验收对标。

## 一、交付内容

源码树按用途分为接口、实现、单文件形式、构建模板、示例、测试与工具七部分。内部头文件 `sp_internal.h` 与 `sp_nuclides_data.h` 不安装，后端只包含 `include/specpipe.h`。

```
c_port/
  CMakeLists.txt              构建、安装与测试规则
  DELIVERY.md                 本说明
  cmake/
    specpipe.pc.in            pkg-config 模板
    specpipeConfig.cmake.in   CMake 包配置模板
  include/
    specpipe.h                公开接口，唯一需要包含的头文件
  src/
    sp_core.c                 数值工具、稀疏矩阵、核素库视图、上下文
    sp_module.c               统一调用入口与资源释放
    sp_calibration.c          刻度两阶段与响应矩阵
    sp_deconvolve.c           MLEM 反卷积与峰表提取
    sp_identify.c             识别矩阵、稀疏回归与显著性判定
    sp_internal.h             库内部共享声明
    sp_nuclides_data.h        编译期生成的核素线表静态数组
  single/
    specpipe.h                公开接口，内容与 include/specpipe.h 一致
    specpipe.c                全部实现合并后的单个翻译单元
    specpipe.pri              qmake 工程引入文件
  examples/
    console/main.c            纯 C 接入模板
    qt5/main.cpp              Qt5 图形界面
    qt5/cli_demo.cpp         Qt5 命令行调用示例
    qt5/preview.png           界面布局截图
  tests/
    test_pipeline.c           端到端对标测试
    consumer/                 外部工程接入检查
    data/                     刻度谱、场景谱、源强与期望结果
    last_run.txt              已通过的对标运行记录
  tools/
    amalgamate.py             生成单头文件与单源文件形式
    gen_tables.py             从 config/nuclides.json 重建核素线表
    export_inputs.py          从 Python 流水线导出对标输入
    package.sh                生成交付压缩包与校验文件
```

核素线表共 66 个核素、225 条线，编译期写入静态数组，运行时不解析配置文件。应用标签共 9 组，默认启用 `calibration_basic`。识别时可通过请求的 `applications` 字段切换标签组。

## 二、运行环境与依赖

库代码使用 C11，只依赖标准库与数学库，没有第三方运行时依赖。Qt5 只用于 `qt5_demo` 与 `qt5_gui` 两个示例，关闭 `SPECPIPE_BUILD_QT5_EXAMPLE` 后构建过程完全不查找 Qt。

- 编译器：GCC 11.4 已验证，需支持 C11 与 `-lm`。
- 构建工具：CMake 3.10 以上，已验证 3.22。
- 数学库：链接参数 `-lm` 已写入 CMake 导出目标与 `specpipe.pc`。
- 示例程序：Qt5 5.15.3 已验证，命令行示例用 Qt5Core，图形界面用 Qt5Core 与 Qt5Widgets。
- 测试输入：纯文本，每行两个数值，依次为道址与 count。

当前构建未启用 OpenMP。旧版 CMake 文件中的 OpenMP 查找没有对应的并行指令，交付版已移除，源码为单线程实现。

## 三、编译、安装与验收

标准构建包含静态库、共享库、端到端测试、单文件形式验收与三个示例。构建开关有四个，分别为 `SPECPIPE_BUILD_TESTS`、`SPECPIPE_BUILD_EXAMPLES`、`SPECPIPE_BUILD_QT5_EXAMPLE` 与 `SPECPIPE_BUILD_SINGLE_TEST`，默认全部开启，后端集成时可全部关闭，只保留两个库目标。

```
cd c_port
cmake -S . -B build -DCMAKE_INSTALL_PREFIX=/opt/specpipe
cmake --build build -j4
cd build
ctest --output-on-failure
cmake --install .
```

`ctest` 使用源码目录 `tests/data` 的绝对路径，不依赖运行时工作目录。四项测试为库版端到端对标、单文件形式端到端对标、生成结果与开发态源码的一致性检查、Qt5 图形界面自检。第三项在找到 Python3 解释器时启用，第四项自动设置 `QT_QPA_PLATFORM=offscreen`，耗时在数秒之间。两个端到端测试也可直接运行，命令为 `./sp_test ../tests/data` 与 `./sp_single_test ../tests/data`。三个示例的运行方式如下。

```
./sp_example ../tests/data
./qt5_demo ../tests/data
./qt5_gui ../tests/data
```

安装后的目录布局固定为 `include/specpipe.h`、`lib/libspecpipe.a`、`lib/libspecpipe.so.1.1.0` 及两个兼容软链接、`lib/pkgconfig/specpipe.pc`、`lib/cmake/specpipe/` 下的包配置文件。共享库带有 `SOVERSION 1`，主版本号内保持 ABI 兼容。单文件形式一并安装到 `share/specpipe/single`，三个文件与源码树 `single/` 一致。

`specpipe.pc` 的 `prefix` 取自 CMake 配置阶段。若用 `cmake --install --prefix` 改变安装位置，应重新配置 CMake，或者直接改用 `include` 与 `lib` 的绝对路径。

## 四、接入方式

安装后有三种接入路径，均已用 `tests/consumer/main.c` 实测通过。该程序只包含公开头文件，调用 `sp_config_default`、`sp_context_create` 与 `sp_context_free`，用于确认头文件、库文件与链接参数就绪。

CMake 工程使用包配置。环境变量 `SPECPIPE_PREFIX` 指向安装前缀，静态库目标为 `specpipe::specpipe`，共享库目标为 `specpipe::specpipe_shared`。

```
cd tests/consumer
SPECPIPE_PREFIX=/opt/specpipe cmake -S . -B b
cmake --build b -j4
./b/consumer_static
./b/consumer_shared
```

pkg-config 与直接编译适合非 CMake 工程。共享库运行时需要能找到 `libspecpipe.so.1`，部署时设置 rpath 或 `LD_LIBRARY_PATH`。

```
export PKG_CONFIG_PATH=/opt/specpipe/lib/pkgconfig
gcc main.c $(pkg-config --cflags --libs specpipe) -o app
gcc main.c -I/opt/specpipe/include -L/opt/specpipe/lib -lspecpipe -lm -o app
```

C++ 工程包含头文件时会自动进入 `extern "C"` 块。`sp_spectrum_t` 的 `channel` 是 `int32_t` 数组，Qt 侧可用 `QVector<int32_t>::constData()` 直接传入，不需要复制。

## 五、单头文件与单源文件形式

后端若不想构建库，可直接使用 `single/` 下的两个文件。`specpipe.h` 与 `include/specpipe.h` 内容一致，`specpipe.c` 把内部声明、核素线表静态数组与五个实现文件合并成一个翻译单元。接口、参数默认值与算法口径和库版完全相同，对外函数符号也同名，两种形式只能选一种编入同一程序，同时链接会造成重复定义。

```
single/
  specpipe.h    公开接口
  specpipe.c    全部实现
  specpipe.pri  qmake 引入文件
```

直接编译只需数学库。库源码按严格 C11 编译零警告。附带的测试程序用了 POSIX 计时函数，编译测试程序时采用 `gnu11`，或在严格 C11 下开启相应的特性宏。

```
gcc -std=c11 -O3 -Isingle -c single/specpipe.c -o specpipe.o
gcc -std=gnu11 -Isingle main.c single/specpipe.c -lm -o app
```

Qt5 工程用 qmake 时，在 `.pro` 文件里加入一行 `include(路径/specpipe.pri)`。该引入文件把 `single` 目录加入 `INCLUDEPATH`，把两个文件加入 `HEADERS` 与 `SOURCES`，并链接数学库，MSVC 下不附加数学库参数。CMake 工程把 `single/specpipe.c` 加入目标源列表、`single` 加入包含目录即可，不需要 `find_package`。

`specpipe.c` 由 `tools/amalgamate.py` 从 `include/specpipe.h` 与 `src/` 生成，生成时检查宏与静态函数是否重名。修改实现应改 `src/` 下对应文件，再运行一次 `python3 tools/amalgamate.py` 重建，不要直接修改生成结果。`ctest` 中的一致性检查会在生成结果过期时失败。安装时这三个文件一并放到 `share/specpipe/single`。

## 六、Qt5 图形界面

`examples/qt5/main.cpp` 是一个可直接运行的 Qt5 Widgets 界面，构建目标为 `qt5_gui`。启动参数是数据目录，目录下放刻度谱、activity.txt 与待分析谱。命令行示例仍由 `qt5_demo` 提供。

```
./qt5_gui ../tests/data
QT_QPA_PLATFORM=offscreen ./qt5_gui --selftest ../tests/data
```

界面上半部分按 Am241、Co57、Cs137 顺序处理刻度谱。导入当前核素谱按钮读取该核素的谱并调用 ADD，库内完成峰拟合，界面随即显示输入谱、按样点参数重绘的拟合曲线与拟合样点表，表内给出标称能量、拟合峰位、净面积、半高宽与约化卡方。下一个核素按钮进入下一步，谱文件缺失时可用跳过当前核素按钮，自动载入可用谱按钮一次扫描目录并跳过缺失项。三个核素合计四条刻度线，正好满足 FINALIZE 的最少样点要求；跳过任一核素会使样点不足四条，完成刻度时库返回 SP_ERR_NO_DATA，界面给出提示。

完成刻度并保存按钮调用 FINALIZE，显示能量刻度斜率与截距、最大残差、响应矩阵规模与效率拟合状态，同时把刻度结果写到结果路径指定的二进制文件。文件内容包含能量轴、能量系数、峰形系数、效率多项式与 CSR 矩阵的六个数组，开头记录魔数与格式版本。

界面下半部分导入新能谱后，能谱解谱与核素识别两个按钮分别调用反卷积模块与识别模块。执行前检查上下文，内存中没有刻度模型时从结果路径读取文件并用 `sp_context_set_calibration` 注入，对应程序重启后直接分析的情形。状态栏写明本次模型来自本次刻度还是磁盘文件。识别标签组下拉框默认 `scene_mixed`，可切换到其他应用组。两个谱图都支持线性与对数纵轴，横轴为道址，纵轴为 count。

`--selftest` 在 offscreen 环境下不显示窗口，依次完成三个刻度谱、FINALIZE、写盘、销毁并重建上下文、从盘加载、导入场景谱、解谱与识别，全部通过时返回 0，该流程已纳入 `ctest`。`--preview` 接数据目录与输出 PNG 路径，生成界面截图，用于无显示环境下的布局检查。

刻度文件约 30 MB，由界面自行读写。后端若在正式产品中持久化，可直接沿用示例里的 `saveCalibrationFile` 与 `loadCalibrationFile`，或替换为自己的二进制方案后从 `sp_context_set_calibration` 注入。界面布局见 `examples/qt5/preview.png`，由 `--preview` 在 offscreen 环境下生成。

## 七、接口契约

三个模块共用 `sp_module_t` 与 `sp_process(module, request, response)`。请求结构里 `op` 决定操作，`spectrum` 指向输入数组，`info` 供刻度使用，`applications` 供识别使用。响应结构里各模块只填自己的字段，其余为空指针。

| 模块 | 创建函数 | 支持的操作 | 响应字段 |
|---|---|---|---|
| 刻度 | `sp_create_calibration` | ADD、FINALIZE、RESET | `calibration` |
| 反卷积 | `sp_create_deconvolution` | RUN、RESET | `peaks`、`deconvolved` |
| 识别 | `sp_create_identification` | RUN、RESET | `nuclides` |

输入谱的两个数组等长，道址按升序排列，从 0 起算。库按道中心线性插值到等间隔能量轴；当数组长度等于 `n_channels` 且道址恰为 0 至 5999 时直接拷贝，不做插值。默认能量轴为 6000 道、每道 0.5 keV、覆盖 0 至 3000 keV。道址与能量的换算由 `bin_keV` 决定，修改 `sp_config_t` 的轴参数后必须重跑刻度，已有矩阵与轴参数不再匹配。

刻度模块采用两阶段时序。每个刻度核素谱调用一次 `SP_OP_ADD`，先验信息可以是核素名，也可以是显式的能量线与发射几率，库内部只做峰拟合并缓存样点。全部谱送齐后调用一次 `SP_OP_FINALIZE`，统一完成能量刻度、峰形系数、效率拟合并生成响应矩阵。样点少于 4 个时返回 `SP_ERR_NO_DATA`。重复 FINALIZE 会先释放旧矩阵再重算，`SP_OP_RESET` 清空样点与完成标志。

`sp_cal_info_t.activity` 必须大于 0，该谱才会产生效率样点。源强与发射几率用于从峰净面积反推全能峰效率。效率多项式写入上下文后，识别矩阵构造时逐元素乘以 `sp_eff(ctx, E)`，不是对结果做事后除法。效率来源的优先顺序是刻度结果、外部注入的刻度结果、`sp_context_load_dir` 读取的 `sp_efficiency.txt`，三者都没有时效率恒取 1.0，识别退化为未修正。

`sp_context_load_dir` 只读 `sp_efficiency.txt`，第一行为五个数值，依次是参考能量 keV 与 log 效率三次多项式的四个系数。文件缺失或格式不符返回 `SP_ERR_IO`。核素线表不从目录加载。

识别模块内部自行执行反卷积并提取峰表，单独调用反卷积模块不是识别的前置条件。需要峰表或解卷积谱时才单独调用反卷积模块。识别请求未指定标签组时启用 `calibration_basic`；混合验证场景用 `scene_mixed`，天然本底场景用 `natural_background`。

版本 1.1.0 增加两个公开只读函数。`sp_calibration_last_fit` 从刻度模块取最近一次 ADD 的峰拟合样点，最多 `SP_MAX_CAL_FIT_POINTS` 条，供调用方绘制拟合曲线与样点表；`sp_pearson4_shape` 给出对称 Pearson-IV 峰形，供调用方按样点参数重绘曲线。两者不改变已有结构体布局，主版本号保持 1。

## 八、内存所有权与生命周期

上下文是刻度结果的持有者。模块持有各自的私有状态，响应持有本次输出。释放顺序为先释放各次响应，再释放模块，最后释放上下文。

`response->calibration` 是上下文借出的只读视图，`sp_response_free` 不释放它，它随 `sp_context_free` 释放。`response->peaks`、`response->deconvolved` 与 `response->nuclides` 归本次响应所有，必须在下一次调用前用 `sp_response_free` 释放。`response->message` 指向库内静态字符串，调用方只读取，不释放，也不应长期保存指针。`sp_response_free` 会把整个响应结构清零，调用方如需保留消息内容应先复制字符串。

`sp_context_set_calibration` 深拷贝传入的结构，包括稀疏矩阵，调用方之后可释放自己的那份。刻度 FINALIZE 写入的矩阵同样由上下文独占。`sp_matrix_free`、`sp_calibration_free`、`sp_peak_list_free` 与 `sp_nuclide_list_free` 均已公开，用于调用方自行构造结构的释放。

库内没有全局可变状态，不同 `sp_context_t` 可在各自线程独立使用。同一个上下文以及挂在它上面的模块不保证并发安全，跨线程共享须由调用方串行化。刻度模块在 ADD 期间持续追加样点，多个线程同时 ADD 会破坏样点数组。

## 九、错误码

状态码为 `sp_status_t`，成功取 0，错误取负值。`sp_process` 的返回值与 `response->status` 一致，`sp_status_message` 返回中文说明。部分模块内部路径使用英文短消息，语义与错误码一致。

| 取值 | 名称 | 触发情形 |
|---|---|---|
| 0 | `SP_OK` | 调用成功 |
| -1 | `SP_ERR_INVALID_ARG` | 空指针、数组非法、谱为空 |
| -2 | `SP_ERR_NO_MEMORY` | 分配失败 |
| -3 | `SP_ERR_BAD_STATE` | 模块状态缺失、上下文轴参数非法 |
| -4 | `SP_ERR_NOT_CONVERGED` | 数值求解未收敛 |
| -5 | `SP_ERR_IO` | 模型文件缺失或格式不符 |
| -6 | `SP_ERR_UNSUPPORTED` | 模块收到不支持的操作码 |
| -7 | `SP_ERR_NO_DATA` | 刻度样点数不足四 |

## 十、配置默认值

`sp_config_default` 写入全部参数，调用方可在 `sp_context_create` 之前逐项覆盖。下表列出影响结果的主要参数，完整字段见 `include/specpipe.h` 的 `sp_config_t`。

| 参数 | 默认值 | 作用 |
|---|---|---|
| `n_channels` | 6000 | 能量轴道数，也是响应矩阵维度 |
| `min_keV` / `bin_keV` | 0.0 / 0.5 | 道中心能量起点与道宽 |
| FWHM 锚点 | 59.54 keV 取 6%，122.06 keV 取 5%，661.66 keV 取 1.487% | 三点分段分辨率模型 |
| `iterations` | 220 | MLEM 迭代轮数 |
| `smooth_sigma_channel` | 0.55 | MLEM 比值平滑宽度 |
| `min_energy_keV` | 40.0 | 峰表提取的低能截断 |
| `min_sigma` | 12.0 | 峰面积显著性下限 |
| `area_window_fwhm` | 3.5 | 峰面积拟合窗口半宽系数 |
| `area_systematic_fraction` | 0.08 | 峰面积系统不确定度占比 |
| `lam` / `z_min` | 1.0 / 3.0 | L1 粗筛强度与 z 检验下限 |
| `k_window` / `floor_keV` | 2.0 / 1.0 | 峰线匹配窗口系数与下限 |
| `resid_max` | 4.0 | 未解释峰的标准化残差阈值 |
| `missing_check` / `visible_fraction` | 0.4 / 0.08 | 伴随线复核比例与可见线门槛 |
| `artifact_windows_keV` | 70 至 78、82 至 88、508 至 514 | 铅特征 X 射线与湮没能区，不参与识别 |
| `symmetric_m` | 25.0 | 对称 Pearson-IV 峰形参数 |
| `window_fwhm_low` / `window_fwhm_high` | 1.8 / 3.0 | 刻度拟合非对称窗口系数 |
| `model_mismatch_fraction` | 0.03 | 刻度拟合模型失配权重 |

## 十一、与 Python 流水线的对标

`tests/data` 包含四个刻度谱、三个场景谱、源强记录、期望识别结果与效率系数，由 `tools/export_inputs.py` 从 Python 流水线产物导出。`tests/last_run.txt` 是已通过的完整运行记录。

| 项目 | C 库实测 | Python 流水线 |
|---|---|---|
| 能量刻度 | 1.00009667 E − 0.073199 | 1.00009259 E − 0.071937 |
| 刻度最大残差 | 0.0187 keV | 0.014 keV |
| 刻度样点 | 6 | 6 |
| 响应矩阵 | 6000 × 6000，非零元 1884844 | 6000 × 6000，非零元 1884844 |
| 列和 | 0.99999998 至 1.00000002 | 归一 |
| 效率多项式 | −0.0379773、−0.401735、−0.778305、−3.91749 | 由同样六个刻度样点拟合 |

C 库效率拟合的最大相对偏差为 0.1399。C 库端到端测试覆盖 `mix_all`、`mix_wide` 与 `single_241Am` 三个场景，均为零误报零漏报，`mix_wide` 命中 8 个核素。Python 流水线另有 15 个场景的完整验证，同样零误报零漏报，C 库未对全部 15 个场景逐一回归。

实测耗时为刻度约 0.1 秒，单次反卷积 0.25 至 0.52 秒，单次识别 0.25 至 0.44 秒，Qt5 端到端约 1 秒。编译器与机器不同，这些数值只作量级参考。

刻度系数与 Python 有 1e-5 量级差异，来源是 C 库用自写的 Levenberg-Marquardt，Python 用 scipy。识别侧另有两处实现差异，FISTA 步长由幂迭代近似最大特征值，协方差由加正则的矩阵求逆代替伪逆。这些差异不改变对标场景的核素判定。

## 十二、当前限制与后续开发项

库本身不提供矩阵文件的读写函数，刻度结果在进程退出后即丢失。Qt5 图形界面示例给出了完整的二进制持久化实现，写盘内容包含能量轴、能量系数、峰形系数、效率多项式与 `sp_matrix_t` 的六个数组，开头记录魔数与格式版本，见第六节。后端可直接沿用该格式，或替换为自己的方案后从 `sp_context_set_calibration` 注入。若不加载文件，重新运行程序需重送刻度谱并再调用 FINALIZE，实测约 0.1 秒。

核素线表固化在 `sp_nuclides_data.h`。修改 `config/nuclides.json` 后须在项目根运行 `python3 c_port/tools/gen_tables.py` 并重新编译，运行时改配置不会生效。线表更新后应重跑识别对标，近邻线核素可能带来误报。

`tools/gen_tables.py` 与 `tools/export_inputs.py` 依赖项目根的 `config/nuclides.json` 以及 Python 流水线的 `data` 目录，交付包单独解压时这两个脚本无法运行。线表与对标数据已随源码交付，常规编译不需要执行它们。重建线表或重新导出对标数据时，把交付包放回项目树再执行。

Qt5 界面自检把约 30 MB 的临时刻度文件写到系统临时目录，交付包不预置该文件，打包脚本排除 `*.bin`。

共线核素组只做内部诊断，不出现在 `sp_nuclide_list_t` 的输出字段中。单个核素的匹配峰最多记录 32 条，超出部分不写入 `matched_peaks_keV`。错误信息中的模块级短消息为英文，状态码与 `sp_status_message` 为中文，后端如需统一语言，替换 `sp_deconvolve.c` 与 `sp_identify.c` 中的字面量即可。

公开结构体采用固定布局，`sp_context_t` 与 `sp_module_t` 保持不透明。增删公开结构体字段、改变字段含义或改变枚举取值须升主版本号并同步 `SOVERSION`。新增函数与主版本号内的兼容改动升次版本号。

## 十三、交付包与校验

`tools/package.sh` 在工程根目录生成交付压缩包，包内只含源码、单文件形式、构建模板、示例、测试数据、对标记录与本说明，排除 `build`、`dist`、Python 缓存与运行时生成的 `*.bin`。

```
cd c_port
bash tools/package.sh
```

产物为 `dist/specpipe-c-1.1.0.tar.gz` 与 `dist/SHA256SUMS`。校验命令为 `cd dist && sha256sum -c SHA256SUMS`。交付时把压缩包、校验文件与 `tests/last_run.txt` 一并提供，接收方按第三节的命令重建并按第四节做接入检查，即可确认环境可用。只需要两个文件时，直接取包内 `single/specpipe.h` 与 `single/specpipe.c`，按第五节加入工程即可，不必执行构建命令。
