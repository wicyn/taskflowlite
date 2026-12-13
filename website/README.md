# TaskflowLite 官网维护

这是独立的静态网站。使用 Vite、原生 ES 模块和 SVG，不要求 C++ 库用户安装 Node.js，也不参加根项目的构建或安装。目标地址：[wicyn.github.io/taskflowlite/](https://wicyn.github.io/taskflowlite/)。

## 开发与预览

在完整仓库的 `website/` 目录执行，建议使用 Node.js 24、npm 和 Git。Windows PowerShell 若限制运行脚本，可用 `npm.cmd` 代替 `npm`。

```sh
npm ci --ignore-scripts
npm run dev
```

`dev` 和 `build` 都会先生成内容。修改头文件、README、示例或基准记录后，重新执行 `npm run generate`，或重启开发服务。编辑 `src/` 内的界面代码可直接热更新。

```sh
npm run build
npm run preview -- --base=/taskflowlite/ --host 127.0.0.1 --port 4173 --strictPort
```

打开 [本地预览](http://127.0.0.1:4173/taskflowlite/)。发布时只需要 `dist/` 的内容。使用相对资源路径和 `#/guide/start` 一类的哈希路由，不依赖服务端路由重写。请用 HTTP 服务，不要双击 HTML 文件。

## 内容与版本

| 内容 | 编辑位置和生成规则 |
| --- | --- |
| 导航、主题、语言 | `src/app.js` 管理路由和偏好，`src/ui.js` 提供双语标签、图标和代码块，`src/style.css` 定义两套主题。文档和工具样式分别在 `docs.css`、`workspace.css`。 |
| 指南与架构 | `scripts/generate.mjs` 按章节从两份根 README 提取 Markdown。增删或移动二、三级标题时，同步修改 `chapters` 映射及 `src/chapters.js` 的目录、关联接口和双语解读。 |
| API | `scripts/api.mjs` 提取头文件中的声明、约束、注释及行号。新增头文件、公共类型或特殊语法时，检查提取规则、`src/english.js` 的英文说明和源码链接。它是针对本仓库的提取器，不是完整的 C++ 解析器；契约以链接的头文件为准。 |
| 示例 | 完整 C++ 源码来自 `../examples/`。按连续两位编号新增文件并在 `src/catalog.js` 增加双语索引、难度和预期行为。首页的三个独立程序位于 `src/snippets.js`。 |
| 性能 | 从两份 README 交叉检查历史表，另从 `data/` 的原始输出生成测量值。更换机器或提交时保留独立记录，更新生成脚本、`src/performance.js` 的环境和对应测试。不要把不同条件的数据拼成一组比值。 |

版本号来自 `taskflowlite/taskflowlite.hpp`。只有 `HEAD` 恰好对应同版本的 `vX.Y.Z` 标签才标为正式版。项目页从当前提交可达的最近三个版本标签读取双语 README 快照，不把当前 API 冒充为旧版 API。浅克隆或没有 Git 元数据时归档可能缺失；要恢复历史，可在浅克隆中执行 `git fetch --unshallow --tags`。构建生成的 `src/generated/`、`public/d2.svg` 和 `dist/` 不入库。

## 验证

先执行 `npm run build`，再在 `website/` 中执行：

```sh
python ../.github/scripts/check_docs.py
npm test
npm run test:cpp
npx playwright install chromium
npm run test:browser
```

- `npm test` 检查依赖、调度、代码生成、尺寸分级、统计、执行记录和 API 行号。`test:cpp` 需要 CMake 3.21+ 与 C++20 编译器，向 `../build/website-cpp/` 写入三个首页程序和一份自动生成的程序，通过 CTest 运行并检查输出。
- 浏览器测试使用生产构建，在 `/taskflowlite/` 子路径检查路由、静态资源、工具及中英布局。Windows 默认使用已安装的 Chrome，设置 `SITE_BROWSER=msedge` 可改用 Edge；Linux CI 安装 Playwright Chromium 及系统依赖。设置 `SITE_SCREENSHOTS=1` 会把截图写入 `../build/`。
- 修改示例后，在仓库根目录用 `cmake -S . -B build/website-examples -DTFL_BUILD_EXAMPLES=ON` 和 `cmake --build build/website-examples --config Release --parallel` 编译。逐个运行 `build/website-examples/bin/examples/` 下对应配置的可执行程序，核对退出码和预期行为。示例 39 故意演示观察者出错；MSBuild 的聚合执行可能把它输出的 `Observer error:` 当作构建错误。

## 复现与导入

内置实测来自提交 `1d00c97`，Intel Core i7-9750H（12 逻辑处理器）、Windows x64 10.0.26300、MSVC 19.44.35223、Release `/O2`。使用同一二进制运行三轮，25 个场景每轮均校验计数，图表展示中位数与范围。下列 PowerShell 命令在仓库根目录执行，独立编译现有基准程序，不下载其他库：

```powershell
cmake -S website/tests/cpp -B build/website-cpp -G "Visual Studio 17 2022" -A x64
cmake --build build/website-cpp --config Release --target bench_site
1..3 | ForEach-Object { .\build\website-cpp\Release\bench_site.exe }
```

性能中心接受带计数验证的比较基准标准输出，或包含 `rows` 的 JSON。可以直接导出内置数据作为模板。顶层可填写 `version`、`environment`、`baseline`；每行需要字符串 `id`、`name`，正整数 `threads`、`count` 和正数 `lite`（总毫秒）。`base` 为同条件参照总毫秒，`bytes` 为可选的实测字节数。扩展比分组依据是相同 `id` 和 `count`，必须既有单线程又有多线程记录。没有测量依据时禁用对应指标。基准 10、11、13 按内部迭代次数计，其余按执行次数计；均值不是单任务延迟。

工具在浏览器本地处理导入内容，单文件上限 5 MiB。任务图保存在当前标签页会话中，长期保留请导出 JSON。

- **Graph Studio**：最多 80 个节点、800 条边。JSON 格式为 `nodes`（`id`、`name`、`duration`，可选 `left`、`top`）和 `edges`（起点、终点 ID 对）。生成的 C++ 表达依赖并打印任务名，不把教学时长变成真实延时。
- **D2**：支持节点、标签、定向依赖链和 `Flow::dump()` 的扁平预览，不是通用 D2 渲染器。带环的控制流不能直接转为静态 DAG；请用 JSON 保留时长和位置。
- **调度、协程、内存**：均为教学模型，时间单位为 tick，不能替代运行时跟踪或用于预测性能。
- **Trace**：接受 Chrome Trace 的数组或 `traceEvents` 对象，最多 30,000 条事件。只处理 `ph: "X"`，需要 `name`、`tid`、`ts` 和正数 `dur`（微秒）；按 `pid:tid` 合并重叠忙区间。仅当有 `args.ready_us` 时计算等待时间，不能据此推算调度器自身开销。示例 21 的截断日志没有完整时间戳，不能当作真实时间线。

## GitHub Pages

1. 在仓库 **Settings → Pages → Build and deployment** 将 **Source** 设为 **GitHub Actions**，确认允许 `github-pages` 环境从 `main` 部署。
2. 提交网站源码、锁文件、根 README 及 [发布工作流](../.github/workflows/website.yml)。PR 只做检查；推送到 `main` 或在 `main` 手动运行 **Website** 后，全部检查通过才会上传 `website/dist/` 并部署。
3. 在 Actions 的 `deploy` 任务查看实际 URL，核对首页、`#/guide/start` 和 `#/lab/graph`。如果给现有提交补打标签，手动重新运行工作流以刷新版本。仅部署任务申请 Pages 写入和 OIDC 权限。
