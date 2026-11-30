# 系统架构设计

## 标签页与多窗口增量契约（2026-11-30）

范围：一个窗口内以标签页同时打开多个 PDF；标签页可在窗口间移动（拖出标签栏成为新窗口，拖到另一个窗口并入其标签栏）；允许多开进程；在已运行时从系统打开 PDF 交给正在运行的实例。不改变存储格式、坐标或渲染路径。

**模块与所有权**

| 模块 | 线程 | 职责 |
| --- | --- | --- |
| `AppHub`（进程唯一） | UI | 拥有每个标签页的 `ShellState`（父对象）和唯一的 `WorkspaceState`；登记窗口及其标签模型、按最近使用排序；决定 PDF 打开到哪个标签页；关闭标签页、窗口关闭后删除其状态；标签页在窗口间移动；全应用一致的主题 |
| `DocumentTabs`（每窗口） | UI | `QAbstractListModel`，元素为 `ShellState*`（不拥有，`QPointer`）；当前标签页；同步 `ShellState::foreground` |
| `ShellState`（每标签页） | UI | 原单文档会话：文档、页面缓存、标注、存储、搜索、OCR。新增 `foreground` 与可写 `themeMode` |
| `PdfThread`（进程唯一） | UI 管理 | 全进程唯一的 PDFium 线程；首个使用者启动，最后一个释放者停止并 join |
| `SingleInstance` | UI | 本地套接字（每用户、每数据目录一个名称）转交待打开的 PDF |
| `Main.qml`（每窗口） | UI | 标签栏 `TabStrip`；每个标签页一个 `WorkspaceFrame`（`Repeater` 委托，后台标签页隐藏但保留） |

**PDFium 线程**：每个标签页仍有自己的 `PdfWorker`（自己的文档句柄、请求槽和取消版本），但所有 worker 都 `moveToThread` 到同一个 `PdfThread`。该线程的事件循环逐个执行各 worker 的排队调用，因此 PDFium 调用在全进程内串行，符合 AGENTS.md §6 的“一个 PDFium 专用工作线程”。依据：所用 PDFium 头文件 `fpdfview.h` 写明 “None of the PDFium APIs are thread-safe. They expect to be called from a single thread.”。`FPDF_InitLibrary`/`FPDF_DestroyLibrary` 由首个/最后一个 `Engine` 调用（引用计数）。`nativeHandles` 统计是进程级的：关闭一个标签页后它反映的是其余文档的句柄数，全部关闭后为 0。

**关闭与生命周期**：关闭标签页 = 从模型移除 → `beginShutdown()`（先保存练习，再在 PDFium 线程关闭文档）→ worker 发出 `stopped` 后 `shutdownComplete` → `AppHub` `deleteLater` 该 `ShellState`；其析构对已停止的 worker 只做 `deleteLater`（在 PDFium 线程删除），不阻塞 UI。未经 `beginShutdown` 被析构（测试或异常路径）时，析构函数在 PDFium 线程上阻塞地关闭文档并删除 worker，等价于原来 join 专用线程。最后一个 `PdfThread::release()` 停止并 join 线程；排队的 deferred delete 在线程结束时执行。关闭窗口 = 关闭其全部标签页，全部完成后窗口才真正关闭，之后 `AppHub` 删除窗口再删除状态。窗口的最后一个标签页按 ⌘W 只关闭文档、回到书架（与原行为一致）。

**后台标签页**：`DocumentTabs` 只让当前标签页 `foreground=true`。后台标签页：`schedule()` 不再提交 PDFium 请求（共享线程只为前台服务），整书后台 OCR 暂停并让出在途页，CPU 页面缓存降到 `ReadingConfig::backgroundCpuBytes`（16 MB）但不淘汰屏幕上的页（`ReadingModel::limitCpu`，可低于 GPU 预算的 2 倍，因为后台不再渲染）。切回时恢复原预算并重新调度，页面立即可见，再补清晰度。其 QML 页面 `visible:false`，快捷键因已有的 `visible`/焦点条件全部失效（`Ctrl+,` 也已加上 `frame.visible`）。

**打开路由**（`AppHub::openUrl`）：同一文件（绝对路径或规范路径相同）只在一个标签页打开——已打开则切到那个标签页并带到前台（练习数据由该标签页持有锁）；否则用指定窗口（无指定时用最近使用的窗口）的当前空标签页；否则在当前标签页右侧新建标签页。书架、生词本来源、拖入文件、⌘O、Finder/资源管理器“打开方式”、命令行、第二个进程转交都走这一路由。续读页码由每个标签页的 `WorkspaceFrame.load(url, page)` 处理。

**多窗口与拖拽**：标签栏在窗口有两个及以上标签页时显示（与 macOS 预览/访达一致）；进程有两个及以上窗口时每个窗口都显示，这样拆出的单标签页窗口也能把标签页拖回去。拖动中 `AppHub::dragTab` 用与 `dropTab` 相同的判定（`dropTarget`）标出将要并入的窗口：其 `DocumentTabs::dropHover` 为真，标签栏显示强调色边框和“松开以并入此窗口”；松开、取消或回到源窗口时清除。拖动标签页在栏内重排；拖离标签栏超过 48 px 或拖出窗口后松开，调用 `AppHub::dropTab`：松开点在另一个 LinguaPDF 窗口上（不在源窗口内）→ 并入该窗口标签栏，源窗口若已空则关闭；否则新建窗口（与源窗口同尺寸，左上角在指针附近）。窗口唯一的标签页不能拆成新窗口，但可以拖到另一个窗口上并入，源窗口随即关闭。移动只是把同一个 `ShellState` 交给另一窗口：文档不重新打开、会话号不变、标注与撤销历史不变；新窗口的 `DocumentView` 以 `shell.scrollOffset` 作为初始位置。⌘N / Ctrl+N 新建空窗口（相对当前窗口错开 32 px）。

**应用图标菜单**（`installAppIconMenu`）：macOS 程序坞图标右键菜单有“新建窗口”。本应用不用 Qt Widgets，没有 `QMenu::setAsDockMenu`，因此在 `appiconmenu_mac.mm` 中把 `NSMenu` 交给 Qt 应用代理的 `dockMenu` 属性（运行时 `respondsToSelector` 检查，失败只记日志）；启动日志 `dock_menu items=1 first=新建窗口` 记录的是代理对 `applicationDockMenu:` 的实际返回。Windows 任务栏跳转列表有“新建窗口”任务（`ICustomDestinationList` + `IShellLink`，参数 `--new-window`）；新进程把 `{"open":[],"window":true}` 交给运行中的实例，后者 `AppHub::newWindow()`；无实例时按正常启动显示窗口。标题随界面语言切换。

**共享工作区**：所有窗口共用 `AppHub` 的一个 `WorkspaceState`，避免同进程多个副本各自整文件写回书架而互相覆盖。`document`（新单词来源）在切换标签页、窗口激活和文档载入时设为前台文档；书签改用按文档的 `bookmarksFor(url)` / `toggleBookmarkFor(url, page)`，不依赖 `document`。文字样式、勾选框样式和后台 OCR 开关仍保存在工作区，任一标签页修改后经 `preferencesChanged` 同步到同进程其他标签页。没有 `hub` 时（GUI 测试）`Main.qml` 自建 `WorkspaceState`，行为与以前单文档窗口相同。

**系统输入法**：每个窗口一个 `InputSourceSwitcher`。有两个及以上窗口时只有活动窗口视为“文档已打开”，非活动窗口恢复原输入法，避免两个窗口争夺输入法。

**多开与单实例**：不带 PDF 启动（或 `--new-instance`）的进程总是独立实例（“双开”）。带 PDF 启动时，先连接 `SingleInstance::defaultName()`（`LinguaPDF-` + 数据目录 SHA-256 前 16 位，`LANGLERN_WORKSPACE_DIR` 隔离测试）；接收方解析 `{"open":[绝对路径…],"window":可选布尔}`、回复 `ok` 后经 `AppHub::openFiles` 打开，发送方退出；无人接收或 1.5 s 内未确认时自行打开。接收方是第一个启动的实例；它退出后，下一个被激活的实例接管（激活时重试 `listen()`）。`listen()` 先探测是否已有存活接收方（Windows 允许多个进程监听同名管道），Unix 上清除崩溃残留的套接字文件。Windows 发送方调用 `AllowSetForegroundWindow(ASFW_ANY)` 让接收方能把窗口带到前台。macOS 上 Finder 打开文件由系统以 `QFileOpenEvent` 交给运行中的应用，同样走 `AppHub::openFiles`。依赖：Qt Network（qtbase 的一部分，与已用 Qt 模块同一许可证与部署方式）。

**已知限制**：同时运行的两个**进程**各自持有一份 `WorkspaceState`，仍可能互相覆盖书架/生词本文件（多开进程此前即存在；同一进程内的多窗口已避免）。同一文件在两个进程中打开时，后打开者的练习数据为只读（已有存储锁行为）。拖出到新窗口的位置以 Qt 报告的全局坐标为准，未在多显示器混合 DPI 上验证。

**测试**：`langlern_tests tabs`（共享 PDFium 线程与关闭、标签模型、后台预算、打开路由、窗口间移动、鼠标拖动重排、关闭窗口、主题同步、单实例转交与消息校验、固定真实教材两标签页）。

## 全文搜索增量契约（2026-11-28）

范围：搜索 PDF 原生文字层和全书后台识别已保存的整页 OCR（`OcrBookReader`，见 OCR_SELECTION.md）。不重做 OCR 队列；未识别的扫描页不在结果中，搜索框显示被跳过的页数。框选区域识别的结果不进入书目存储，因此不参与搜索。

**模块**

| 模块 | 线程 | 职责 |
| --- | --- | --- |
| `src/pdf/textsearch.*` | 任意（纯函数） | 折叠、行连接、匹配、上下文片段 |
| `src/pdf/textbands.*` | 任意（纯函数） | 选区与搜索命中共用的高亮几何（从 TextSelection 移出，行为不变） |
| `PdfWorker::extractText` | PDFium | 文字层车道：优先级低于所有渲染请求 |
| `SearchWorker`（`src/app/searchworker.*`） | 新的低优先级 “Search” 线程 | 读取存储的 OCR 页；缓存 PDF 文字层；匹配；分批输出 |
| `DocumentSearch`（`src/app/documentsearch.*`） | UI | 查询、防抖、按页排序的结果模型、当前命中、高亮 |
| `SearchPanel.qml` 和 `DocumentView` 中的两层 `SelectionItem` | UI / Scene Graph | 搜索框、结果列表、命中高亮 |

**匹配规则**（`TextSearch`）：
- 页面字符和查询按同一规则折叠：NFKD 分解，再做 Unicode 大小写折叠；默认去掉非间距组合符号（重音）。另外 œ→oe、æ→ae、ß→ss，弯撇号统一为 `'`，U+2010/2011 统一为 `-`。
- 区分重音时保留组合符号，命中也不能停在一个分解字符的中间，所以 “e” 不会命中 “e+◌́”。
- 空格和换行连续出现时折叠为一个空格。两侧都是中日韩字符时，不插入空格，OCR 在汉字间插入的空格也去掉，因此中文按子串匹配。
- 行尾的 `-`（前面是字母）、PDFium 的 U+0002 和软连字符 U+00AD 在可搜索文本中记为一个连字标记，同时吞掉后面的换行。匹配时，这个标记可以对应查询中的 `-`，也可以跳过：“élève” 和 “porte-monnaie” 都能跨行命中。行内的 `-` 仍是普通字符。
- 每个可搜索字符单元记录它来自哪个原字符；命中映射回原字符区间 `[first,last]`，再扩到同一字形的完整字符。
- 高亮带由 `TextBands::bands` 计算，与选区高亮完全相同：归一化显示坐标，已包含 /Rotate 和裁剪；竖排文字每个字形一块。缩放不会改变高亮带。

**数据流**
1. 输入后防抖 200 ms，Enter 立即开始。新输入立刻递增 generation 并取消两条车道。
2. `ShellState::prepareSearch` 按距离当前页由近到远排页（距离相同时后一页优先），把 `OcrBookQueue` 中为 Done 的页标为存储页，并附上 reader。
3. `SearchWorker::run` 先通过 `needText` 把既不是存储页、又不在缓存中的页交给 UI，UI 转给 `PdfWorker::extractText`。然后它在本线程逐页读取存储页并匹配。两条车道同时运行，各自按由近到远的顺序处理。
4. PDFium 车道只在 `drain()` 没有渲染请求时运行，每片最多 8 ms（`SearchConfig::pdfSliceMs`）。片内每读完一页都检查是否有新的渲染请求；文档只用已打开的会话读取，搜索从不打开或切换文档。
5. 结果最多每 16 ms 合并成一批发出，但首批命中立即发出。`DocumentSearch::accept` 检查 session 和 generation，按页码和字符顺序插入。
6. 选中某个命中时发出 `revealRequested`，`ShellState::revealArea` 把命中滚到视口上方约 1/3 处；放大后视口比页面宽时，水平方向也让命中居中。

**线程与生命周期**
- PDFium 调用仍然只在唯一的 PDFium 线程上，搜索线程不调用 PDFium。存储页读取发生在搜索线程，书目存储是原子替换的，reader 可在任意线程使用。
- 取消：两条车道都用原子 generation，在页与页之间检查（PDFium 车道在单页字符循环内也检查）。已经开始的单页 `FPDFText_LoadPage` 无法中断，结束后结果作废。
- 过期结果：UI 丢弃 generation 或 session 不符的批次。切换或关闭文档、更换识别语言、清除本书识别结果时，调用 `DocumentSearch::reset`，停止搜索并清空结果；书目存储打开后用当前查询重新搜索一次。
- 退出：`beginShutdown` 先 reset，再让 Search 线程退出；worker 随线程结束删除，此后不再访问它。PDFium 线程停止时，未完成的文字任务也被丢弃。

**扫描还是建索引（测量依据）**

数据来自 `benchmarks/run-search.py` 的 cost 阶段（M4，Release，热缓存）：
- 固定教材已存储的 OCR：153 页，309,665 字符。逐页读取、SHA-256 校验和解码共 24–27 ms，首次冷读 46 ms；匹配 2 ms；一次全书扫描 26–48 ms，约 0.2 ms/页。照此推算，1000 页约 0.2 s。
- 合成文字层 PDF：300 页，89 万字符。`FPDF_LoadPage` 加 `FPDFText_LoadPage` 约 1.6 ms/页，取字符约 0.014 ms/页，匹配约 0.016 ms/页。

结论：不建持久索引，每次搜索都逐页扫描。
- OCR 存储页不缓存，靠 OS 文件缓存。
- PDF 文字层的成本几乎全在 PDFium 加载页面，所以 SearchWorker 在本会话内用 LRU 缓存已读的 `TextSnapshot`。预算是 `SearchConfig::nativeTextBytes` = 32 MiB，按 `TextPage::bytes()` 计（约 48 B/字符，约 70 万字符）。没有文字层的页也缓存，只占几十字节。修改查询后重搜，不再访问 PDFium。
- 超出预算的页以后重新读取。

**固定教材本机回归**（2026-11-28，M4、macOS 27.2.1、Qt 6.8.3 Release、144 Hz；`benchmarks/results/search-20261128-01/`，命令 `run-search.py --repeat 3 --seconds 20`，OCR 存储复制自 `ocr-book-20261127-01`，153 页全部已识别）：
- 首个结果与全书搜索（从第 34 页开始，3 次）：bonjour 9 处，首个 12.4 ms，全书 52–62 ms；eleve 87 处，1.1–12.5 / 40 ms；français 83 处，0.8–12.4 / 39–41 ms；leçon 49 处，11–12.6 / 38–40 ms；aujourd'hui 17 处，12 / 37–38.5 ms；zzzz 0 处，全书 34–37 ms。首个结果约 12 ms 多为 UI 线程在帧之间才处理排队信号，未单独证实。
- 滚动帧时间（每秒一屏，Qt frameSwapped 间隔，3×20 s 合并）：全书搜索连续运行（每轮约 615 次搜索）时 P50 9.60 / P95 13.95 / P99 15.00 / 最大 17.05 ms，超过 16.67 ms 的 4 帧（5809 帧）；不搜索时 9.66 / 12.86 / 13.72 / 18.50 ms，1 帧（5895 帧）。进程峰值 RSS 438–461 MiB 对 427–428 MiB（整个测试进程）。
- 原 PDF SHA-256 前后一致（`c34e87b6…98d4b`）。没有存储时 153 页都报告为未识别，提示正确。

**内存预算**
- 缓存不超过 32 MiB。
- 结果不超过 5000 处（`SearchConfig::maxHits`），每处包含两段约 40 字符的上下文和少量矩形。
- 每条车道一次只处理一页临时文字，单页上限仍是 65536 字符。

**限制**
- 当前一处命中的高亮在结果列表外没有“第几页”的浮标。
- 后台识别完成新页后，不会自动增量重搜，只提示“后台识别完成后可再次搜索”。
- OCR 错字会影响命中。
- 文字层的字符顺序由 PDF 决定，多栏页可能出现跨栏的“短语”命中。

## Supertonic 3 法语男/女声增量契约（2026-11-11）

用户要求提高朗读音量与清晰度，并改用 Supertonic 3 的男声 M1 与女声 F3，默认男声，可在设置中切换；本节替代下文 Pocket TTS / Estelle 契约（其余线程与生命周期约束沿用）。独立 C++20 DLL `langlern_speech` 直接调用 ONNX Runtime 1.23.2 CPU 执行时长预测、文本编码、8 步流匹配和声码器四个图，按名称绑定输入；Qt Core 只用于 Unicode NFKD 规范化、JSON 资源和文本切分。不需要 G2P/espeak、SentencePiece、Python、GPU 或网络。应用侧 `NaturalSpeech` 通过窄 C ABI（创建/采样率/生成/销毁）延迟加载，校验内嵌 `speech.lock.json` 中的全部文件散列后才加载模型。

文本先按段落和句末标点切成单句（超过 200 字符按逗号/分号、再按空格切开），每句独立生成整句 PCM，句间插入 0.3 s 静音；首句越短，首音越早。模型是非流式的：一句的推理不能中途中止，但每个图调用之间以 count=0 回调轮询请求版本，停止后丢弃结果，不把丢弃描述为中断底层调用。每句经响度归一（20 ms 帧、−45 dBFS 门限、目标有效 RMS −16 dBFS、增益限制 0.25–8×）和零相位前瞻峰值限幅（−1 dBFS 上限、3 ms 前瞻、50 ms 释放）后，以 ≤4096 样本切片进入既有 2 MiB 有界队列；播放线程按模型采样率 44.1 kHz 打开 WinMM，SoundTouch 保持音调调整语速。推理 intra-op 线程数为 min(4, 逻辑核/2)，与 PDFium 专用线程无关。

声音选择：服务层固定提供 `natural:fr:male`（M1）与 `natural:fr:female`（F3）两项；`frenchVoice`（male/female，默认 male）作为偏好保存在 WorkspaceState 的 library-v1.json，ReaderPane 启动时载入后再回写。未显式选择声音时法语按偏好解析；选择任一自然法语项也会更新偏好。其他语言继续使用 SAPI 声音。

## Pocket TTS / Estelle 增量契约（2026-10-19，已被上节替代）

用户改选 Pocket TTS 法语模型及 Estelle 女声，停止 1.6B/CML 方案。采用独立 C++20 ONNX 推理适配器、固定新版 6 层法语 INT8 模型及官方预计算 Estelle KV，ONNX Runtime CPU 与 SentencePiece；不带 Python/PyTorch/CUDA、HTTP 服务或声音克隆。旧社区导出存在真实短句截断及静音，未进入最终候选；改用 Vincweb 固定转换，体积更小。独立 DLL 使用既有 Qt Core 处理 Unicode/元数据，应用通过窄 C ABI 调用，不在启动阶段链接/加载模型。SoundTouch 使用独立可替换 DLL 保持语速调整时的音调，随包保留 LGPL 通知、固定源码与构建说明。

每段最多 50 token；预计算语音 KV 恢复后预填文字，NaN 标记首个声音 latent；动态状态由 ONNX 输出独占管理，不进行输入/输出别名。Mimi 真正零长度状态按模型清单构造，first=true。逐帧生成与解码在 speechThread 串行执行，输出经有界队列交给播放器；不额外创建推理线程或无界 latent 队列。生成上限未得到完整结束信号时明确报错。固定 JSON Unigram 词表转换为保持编号/分数的 SentencePiece 表，identity 归一化；自然语言 Unicode token 已对照官方 tokenizers，模型控制标记字面量按普通文本处理。

现有 OfflineServices 仍作为选区朗读唯一入口；Windows 自然语音在既有 speechThread 中延迟加载，PDFium 线程不变。模型句柄及 DLL 在该线程创建/销毁。流式 PCM 经有界队列交给独立播放线程，WinMM 句柄和 SoundTouch 对象由播放线程独占；暂停/继续/停止使用既有原子控制状态，不等待推理回调才能停止声音。请求版本隔离旧结果；排队的旧任务在开始前拒绝。仅一个模型和一个固定女声，不增加任意声音克隆功能、服务器、账号或网络请求。闲置后在正确线程卸载模型；退出先失效，再结束音频与推理、释放模型和库。

运行前验证随包 manifest 的固定文件与散列，启动窗口前不扫描/加载模型。新增声线只在语音包存在时列为可用；选中 Estelle 时缺文件/模型损坏/音频设备失败必须明确报错，不切换为其他声音。应用本体保持 C++20/Qt 6.8.3，所有音频和推理耗时均在后台。Windows 本机为本轮验收范围，macOS 不宣称已实现。实现、许可证、体积和实测见 NATURAL_SPEECH.md。

## OCR 与统一选文增量契约（2026-10-19，实施前）

用户授权增加免费离线 OCR、页面选文及文本框选区复制/朗读。原“第一版不实现 OCR”属于历史范围，本次授权覆盖该项。自动模式单击/单次按住沿用现有行为，双击的第二次按住拖动进入页面选文；文本框内部仍由 TextEdit 处理普通拖选。页面选区使用无焦点浮层，文本框选区复用格式工具条，按钮不抢编辑器焦点或提交 IME。

新增最小 OCR 服务：Tesseract 5.5.1 + Leptonica 1.85.0，固定源码与法/英/简中模型散列；精简构建禁用网络、训练工具、OpenMP 和不需要的文件解码库，保留内部像素处理需要的 libpng 1.6.58 / zlib 1.3.2。PDFium 专用线程按需生成受限底图快照，独立 OCR 线程识别，无 PDFium 句柄跨线程。结果含字符、词间隔、行边界及引擎阅读顺序，转换到既有归一化显示坐标后交给 TextSelection；PDF 页面坐标仍为标注持久化标准。原生文字优先；空文字扫描页按需 OCR，混合页可显式识别当前页或框选区域。识别结果缓存不改写原 PDF，键包含文档 SHA-256、页码、引擎/模型版本、语言、区域和输入尺寸；缓存有内存及磁盘预算，错误、缺模型和过期结果均明确处理。会话/语言变更清空单槽待办并丢弃在途旧结果；识别阶段使用 ETEXT_DESC 协作取消和 30 秒期限，但初始化/版面分析不保证可立即打断。正常退出异步等待 OCR/PDF 两线程结束后才关闭窗口，析构中的 wait 仅为安全兜底。

朗读沿用系统离线声音，枚举实际可用声音并匹配语言，法语优先；独立播放状态支持暂停/继续/停止及语速，长文本分段而非静默截断。Windows 本机和固定真实教材是本轮验收范围，macOS 实机保持待验证。实施、构建、交互和真实教材结果汇总到 docs/OCR_SELECTION.md。

## 横线填写与文字尺寸增量契约（2026-10-17）

后续增量支持规则点状/短划虚线：在原实线检测之外检查重复标记的间距、长度、上下平坦性、留白和相邻表格竖边，仍只处理已渲染图像并受同一尺寸/数量预算限制。紧凑虚线区域使用 14 PDF pt 输入高度，复用 TextNote 并选择 9 pt 基础字号；删短后恢复紧凑高度，避免占用下一行。提示在鼠标按下时立即创建并聚焦既有编辑器，避免 hover 状态变化使 released/clicked 事件丢失。固定真实教材的结果见 [DASHED_LINES.md](DASHED_LINES.md)。

2026-10-20 长虚线修复：点状/短划检测改用半径约 1 PDF pt 的窄带投影，使用滑动列墨点计数避免重复扫描整条窄带；平坦性、留白和表格检查仍读取原像素。各条已验证片段按基线区间和不超过既有短划间隙的水平距离合并，保留整段左右端点及 14 pt 紧凑高度。移除虚线长度小于页面 80% 的限制；达到 128 个候选后继续补全已有候选、不再新增。分析图像预算和工作线程不变，最终全长仍通过既有 maximumWidth 传到文本框，不改排版及持久化格式。原有已保存文本框尺寸保留，修复适用于重新检测后新建的填写栏。验证及局限见 [LONG_DASHED_LINES.md](LONG_DASHED_LINES.md)。

同日追加真实页抽查后，进一步处理扫描缩放造成的浅色点丢失与点粘连：保留原阈值，另以横纵四向背景对比度查找淡线种子，临时灰度掩码不超过 2 MiB，候选共用原数量上限。仅对已验证虚线种子沿细线补全左右端；跟踪受种子绝对基线范围、留白及原间隙上限约束，印刷内容/竖向障碍触发停止，不当成普通间隙跳过。候选检测使用各自未投影像素；端点补全读取原始灰度及局部对比度。全文只分析既有页面图像，不增加 PDFium 解码、UI 线程工作或持久化字段。页 39 填写线与随机抽到的长分隔线分开验收，不宣称已具备答案栏语义分类。

高 DPI 滚动复测确认预取 `previewOnly` 的 480 px 图像仍可能产生局部候选，因此预览帧不再提交答案几何，仅正式渲染更新候选。ReadingModel 复用原 `answerLinesReady=false` 路径，在预览替换底图时保留已有正式几何；未有正式几何的页面等待正式结果。不增加后台任务或解码。回归使用真实滚动后的点击/框宽断言，以及 PDFium 线程的“正式→预览→正式”真实帧和缓存保留测试。

2026-11-09 点线/短划检测重写为连通域链：局部纸色对比度掩码 → 行程并查集 8 连通域 → 细标记按间隙/高差连成链 → 整链判定规则间距、留白、对比度与表格边界，并合并仅隔短空白的共线链。替代窄带投影与端点跟踪，消除结果随缩放渲染宽度变化而漏栏或只覆盖一段的问题；实线检测、预算、线程与数据格式不变。OCR/原生选文高亮改为按行连续选区带。详见 [LONG_DASHED_LINES.md](LONG_DASHED_LINES.md) 末节。

PDFium 工作线程从现有页面渲染结果检测清晰水平实线及其上方空白，不增加 OCR 或额外页面解码。检测尺寸与每页候选数受限；候选是归一化显示坐标值，与 PdfFrame 一起接受会话/版本检查，随 ReadingModel 页面 CPU 缓存共同保存和淘汰，候选容量计入 CPU 预算，避免返回缓存页后提示丢失。悬停只更新一个提示区域，自动/文字模式点击时通过现有 AnnotationModel 和 TextNote 创建答案；已有答案优先，画笔/原文选择/批改/点读不启用提示。页面旋转、裁剪、双页和缩放复用现有几何转换。

自动文本框按当前全文自然宽度与排版高度双向调整，不再因换行或曾达到页面边缘而永久锁宽。手动 resize 设定的尺寸在继续输入时保留；删减文字时解除尺寸下限和锁宽，以原宽度作为换行上限，避免旧快照中的自动锁宽阻止收缩。横线创建时初始宽度匹配横线，随后以该长度作为自动宽度上限；新增可选 maximumWidth 保存为 PDF 单位，旧快照缺失时默认 0（页面可用宽度）。内容、格式、IME、撤销和导出沿用同一文本框及数据路径。检测为启发式，倾斜/虚线/低对比度横线与表格语义不保证识别，未识别处继续普通输入。

## 2026-10-17 自由画笔增量契约

画笔设置在自动/书写模式均有独立入口，提供 0.5–16 PDF pt、六种预设颜色、自选颜色及粗细预览。颜色与宽度在起笔时固定，修改设置不重渲染 PDF 内容。

`src/pdf/inkpath.h` 定义原始 PDF 采样点之间的中点二次 Bézier 曲线，显示、擦除/移动命中与 PDF 矢量导出共用。曲线端点保留，位于相邻采样点凸包内，避免插值过冲。原始点和现有存储格式不变；旧笔迹重新打开时也使用平滑显示/导出，外观会较原折线圆润。没有压感笔宽、预测输入或 Procreate 等效手感承诺。

Scene Graph 按屏幕曲率细分曲线，使用预乘颜色的顶点几何和一个物理像素的透明羽化边缘；起止端点、单击点及精确回折用圆形连接。沿用每 128 个原始点分块，只重建原末点所在块及后续尾块，避免每帧重建整笔。页面尺寸、PDF 投影或 DPR 改变时重建。所有节点及几何继续由场景图拥有，使用 Qt 6.8 公开 API，无新产品依赖。

依据：[Qt 顶点颜色材质与预乘透明度](https://doc.qt.io/qt-6.8/qsgvertexcolormaterial.html)、[QPainterPath 二次曲线](https://doc.qt.io/qt-6.8/qpainterpath.html)。实际验证和限制见 [INK_SMOOTHING.md](INK_SMOOTHING.md)。

当前正式实现以文末阶段 2–7 契约及实现补充为准；前文阶段 0/1 契约保留历史验证边界，完整架构章节描述后续方向。

## 阶段 1 实施契约（2026-10-15，编码前）

用户授权阶段 1，macOS 全部实机检查延至整个项目完成后。正式入口为 `src/app/`，QML 模块位于 `qml/Langlern/Shell/`；`langlern` 只链接 Qt，不链接、初始化或调用 PDFium。阶段 0 adapter 保留原型目录，待阶段 2 文档服务接口落地时迁移，避免现在把实验导出/调度接口固化为产品服务。共用的 C++20、Qt 版本与警告配置在根 CMake 管理，原型通过显式选项开启。

`ShellState` 在 UI 线程由入口栈拥有，先于 QML engine 创建、后于 engine 销毁。QML 通过必需的强类型属性访问它。它仅接收系统文件选择返回的本地 URL，校验路径/扩展名并保存文件名及诚实的“尚未加载”提示；不读取 PDF 内容，不创建文档会话或工作线程。文件路径不进入诊断日志。浅/深/跟随系统主题由一个状态源驱动，token 负责颜色；不在此阶段写配置文件。

普通启动没有应用自建周期 Timer、动画、字体扫描、后台预热或缓存。只记录 main、QML ready、首帧提交及一次合成快捷键往返；后三者使用同一单调时钟。首帧跨渲染线程通过 queued connection 回 UI，日志仅在 UI 线程输出。自动诊断的合成输入只表示 Qt 事件链响应代理，不等于系统输入或屏幕呈现。启动测量由进程外脚本记录启动请求和接收标记时间，保留采集延迟边界。文件对话框与帮助弹窗按需 Loader 创建。只使用 Qt 6.8 公共 API。

接口：`selectFile(QUrl)`、`clearSelection()`、`cycleTheme()`；状态 `selectedName`、`statusText`、`themeMode`、`dark`。快捷键：标准 Open/Quit、Ctrl/Command+W 清除选择、F1 帮助、Ctrl/Command+Shift+L 切换主题；禁用的未来工具不出现为可执行操作。窗口关闭无需等待 PDF 工作。系统 FileDialog 默认使用本机实现，取消不改变已有状态；首次创建后复用，以免在原生关闭回调内立即销毁 helper。帮助弹窗关闭后卸载。Qt 的 `Ctrl` 描述在 Apple 平台自动映射为 Command，不能改成 `Meta`，依据 [Qt 6.8 QKeySequence](https://doc.qt.io/qt-6.8/qkeysequence.html#detailed-description)。

使用 [qt_add_qml_module](https://doc.qt.io/qt-6.8/qt-add-qml-module.html) 的静态应用自有 QML 模块，Qt 本身保持动态链接；[FileDialog](https://doc.qt.io/qt-6.8/qml-qtquick-dialogs-filedialog.html) 默认本机实现；首帧来自 [QQuickWindow::frameSwapped](https://doc.qt.io/qt-6.8/qquickwindow.html#frameSwapped) 提交代理。仅供诊断的 F6 信号不读取文件或改变产品状态。

日期：2026-10-15。状态：规划已审阅；阶段 0 实施与验证记录见 PHASE0_REPORT.md，不代表产品功能完成。

## 阶段 0 实施契约（编码前确认）

原型全部置于 `prototypes/phase0/`，不建立未使用的产品模块。共用 `PdfWorker` 在唯一 QThread 中创建局部 RAII PDFium 环境、文档、页、文本页和位图。通过 QFile + FPDF_FILEACCESS 按需读取，避免窄路径编码及整本载入。单槽 mailbox 保存最新需求，原子 generation 可在 API 运行期间失效；UI 交付时再次校验。底层同步渲染不会被强制中断，过期仅丢弃结果。退出先失效，worker 异步清理完成后退出进程。（该原型已于 2026-11-13 删除，正式实现见 `src/`。）

`RenderRequest` 包含 session/generation、path、page、pixel width；`RenderResult` 是 QImage 值快照和无句柄 JSON 元信息。像素预算集中在 Config，分配前检查；BGRA 位图写入 QImage ARGB32，白底使输出不含需要猜测的预乘透明度。纹理仅在 updatePaintNode 中创建，由节点拥有，重建时从 CPU 快照恢复。不实施正式 LRU、虚拟滚动或完整标注 UI。

CLI probe 使用相同 worker 执行渲染、坐标对照、文本和独立导出。导出采用 QSaveFile，拒绝已存在目标（同时防止硬链接别名覆盖）；新字体与路径对象在 worker 中创建，保存后重开验证。快照独立的小实验验证 QSaveFile 取消/提交和校验恢复，不代表完整 autosave。字体采用 OFL Noto 的固定来源，开发工具不链接进应用。外部 MuPDF 仅作为本地独立验证工具。

候选锁定 Qt 6.8.3 动态库、PDFium chromium/8100 非 V8/XFA 二进制；以实测和许可产物清单确认。Windows 用现有 MSVC，macOS 的 arm64 路径与 CI 定义可准备，但未实机执行不能通过门槛。

本文件遵循根目录 [AGENTS.md](../AGENTS.md)。实施顺序见 [ROADMAP.md](ROADMAP.md)，指标与实验方法见 [PERFORMANCE.md](PERFORMANCE.md)。除阶段 0 契约中已实施的原型外，本文中的产品类型、路径和接口仍为设计。实际依赖锁定和证据见 [DEPENDENCIES.md](../third_party/DEPENDENCIES.md)，不以滚动版资料代替所选版本审查。

## 1. 目标与范围

为 Windows x64 和 macOS Apple Silicon 提供离线 PDF 阅读与语言练习：连续阅读、缩放、导航、原生文字选择复制、透明文字答案、多色笔迹、擦除、撤销重做、自动保存恢复和导出新 PDF。

性能优先于交互效率，交互效率优先于视觉装饰。数百 MB 至 GB 级扫描教材是核心负载。启动不等待 PDF 初始化；打开文档不整本渲染；用户输入不重新解码 PDF。

固定采用 C++20、Qt 6 / Qt Quick / QML、PDFium C API、CMake。页面通过 Qt Quick Scene Graph 显示，由 Qt RHI 使用 Direct3D 11 / Metal。第一版不实现 OCR、AI、云同步、账号、复杂表单或修改原 PDF 内容。

## 2. 技术决策与验证状态

| 编号 | 决策 | 状态与理由 |
| --- | --- | --- |
| A01 | 一个 PDFium 专用工作线程，所有实例全局串行调用 | 已确定约束；官方头文件声明 API 非线程安全，并非只限制同一文档 [S1] |
| A02 | PDFium CPU 位图 → 不可变图像 → Scene Graph 纹理 | 待原型验证复制次数和图像格式；Qt 使用 GPU 合成不等于 PDFium 已进行 GPU 解码 |
| A03 | 使用公开 QQuickItem / QSGNode / QSGTexture 路径，暂不直接编写 QRhi 命令 | 降低版本和平台耦合；Qt 默认渲染器已经使用 RHI [S2] |
| A04 | 视口驱动任务，预览与目标清晰度分离 | 初步设计；用阶段 0/3 的首次显示、清晰度延迟与峰值内存验证 |
| A05 | 标注独立于 PDF 页面图像，统一使用页面空间数据 | 已确定原则；坐标实现需经旋转、裁剪和高 DPI 样本验证 |
| A06 | 初期使用可版本化的本地 JSON 快照及原子替换，导出写入独立 PDF 会话 | 初步设计；先验证故障恢复、数据量和 PDF 写入可行性，不立即引入数据库 |
| A07 | 初期为单窗口单活动文档；切换前处理未保存状态 | 最小交互设计，不扩展多标签、多窗口；底层仍用会话标识隔离资源 |
| A08 | Qt 优先动态链接；PDFium 优先可追溯的固定构建产物 | 候选方案；链接方式不等于许可义务已满足，阶段 0 完成审查后确认 |
| A09 | 橡皮擦第一版按整条笔迹删除，可一次手势删除多条 | 初步 MVP 决策；简化撤销和持久化，切割笔迹按反馈与性能另行评估 |

不在此时承诺零复制、不受限文件尺寸、确定的内存峰值或任意设备的 60 FPS。

## 3. 模块依赖与运行数据流

下图为运行时消息流，箭头不代表 CMake 链接依赖。

```mermaid
flowchart TD
    UI[QML 界面与输入] --> DM[Document Manager]
    UI --> VP[Viewport Controller]
    UI --> AN[Annotation Engine]
    VP --> RS[Render Scheduler]
    DM --> RS
    RS --> CM[CPU Cache Manager]
    RS --> PR[Page Renderer / PDF 工作线程]
    PR --> PA[PDFium Adapter]
    PA --> RESULT[不可变图像 / 文本 / 元信息]
    RESULT --> RS
    RS --> CM
    CM --> SG[Scene Graph Renderer / GPU 缓存]
    VP --> SG
    AN --> SG
    AN --> ST[Storage Manager / 文件工作线程]
    ST --> EX[导出协调]
    EX --> PA
    DM --> UI
```

编译依赖方向：

1. `domain` 定义 ID、几何、标注值类型和错误，不依赖 QML、Scene Graph 或 PDFium。
2. `pdf` 封装 PDFium 并实现工作线程服务，依赖 `domain`，仅自身接触 PDFium 头文件。
3. `reader` 管理文档、视口、调度及 CPU 缓存，依赖 `domain` 和 `pdf` 服务；不依赖 QML。
4. `annotations` 实现标注与历史命令，依赖 `domain`。
5. `storage` 管理格式和文件写入，依赖 `domain`；导出协调通过 PDF 服务提交任务。
6. `quick` 将模型、图像及输入适配到 Qt Quick，依赖上述逻辑模块。
7. `app` 装配模块并加载 QML。QML 不直接读取磁盘或调用 PDFium。

以上是逻辑边界，初期可仅落成少量库，避免每个类单独建库。测试优先针对无窗口逻辑和真实引擎集成。

## 4. 建议目录与构建目标

以下目录按阶段创建，本次规划不生成空实现文件。

```text
langlern_pdf_editor/
├── AGENTS.md
├── CMakeLists.txt                 # 阶段 0 建立
├── CMakePresets.json              # 可共享配置，不含本机绝对路径
├── cmake/                        # 工具链检查、PDFium imported target、打包支持
├── src/
│   ├── app/                      # main、装配、平台启动集成
│   ├── domain/                   # ID、几何、标注、错误值类型
│   ├── pdf/                      # RAII adapter、worker、renderer、文本及导出
│   ├── reader/                   # document、viewport、scheduler、CPU cache
│   ├── annotations/              # 模型、命中测试、历史命令
│   ├── storage/                  # 格式、恢复、原子写入、导出协调
│   └── quick/                    # QML bridge、PageItem、场景图和 GPU cache
├── qml/
│   ├── Main.qml
│   ├── components/
│   ├── reader/
│   └── theme/
├── resources/                    # 图标、已审查字体、资源清单
├── tests/
│   ├── unit/
│   ├── integration/
│   ├── quick/
│   └── fixtures/                 # 可公开的小型确定性 PDF 与生成脚本
├── benchmarks/                   # 真实引擎与交互实验驱动
├── tools/                        # 采样、样本生成、结果汇总
├── third_party/                  # 依赖来源、版本、校验值、通知文件
├── packaging/                    # Windows / macOS 部署
├── .github/workflows/            # 双平台 CI，按仓库托管方式确认
└── docs/
    ├── ARCHITECTURE.md
    ├── ROADMAP.md
    └── PERFORMANCE.md
```

候选目标：`langlern_domain`、`langlern_pdf`、`langlern_core`、`langlern_quick`、`langlern_pdf_editor`；阶段 0 先建立实际需要的 `phase0_pdf_probe`、`phase0_quick_probe`，核心逻辑成熟后再拆分。测试通过 CTest 注册，优先使用 Qt Test，性能驱动先使用计时与结构化日志，确有需要再引入独立基准库。

应用使用 CMake；PDFium 本身的上游构建流程并非 CMake [S7]。通过固定产物和 imported target 集成，不能假定 `find_package(PDFium)` 在干净环境可用。依赖下载不发生在应用运行时。实际构建命令仅在阶段 0 执行并验证后写入编译说明。

## 5. 主要契约、接口与所有权

下表是建议的应用级接口，不是上游 API 的逐字签名。异步请求返回 ID，通过结果事件完成；错误携带阶段、会话、页码和可读说明。

| 模块 | 建议接口 / 事件 | 所有权与关键约束 |
| --- | --- | --- |
| Document Manager | `open(path)`、`close(session)`；`opened`、`pageInfoReady`、`failed` | UI 线程管理状态，不拥有原生句柄；会话状态为 Opening / Ready / Closing / Closed / Error |
| PDFium Adapter | `openDocument`、`pageInfo`、`render`、`extractText`、`exportCopy` | 仅 PDF 线程可调用；RAII 对象也在该线程销毁，统一初始化和最终退出 |
| Viewport Controller | `setViewport`、`setZoom(anchor)`、`goToPage`、`mapToPage`；`demandChanged` | UI 线程纯计算；使用元信息快照，不为坐标转换同步调用 PDFium |
| Render Scheduler | `replaceDemand`、`cancelSession`；`imageReady`、`textReady` | UI 线程集中调度，不自建第二条 PDF 线程；限制队列、结果和在途资源 |
| Page Renderer | `render(RenderRequest)` → `RenderResult` | PDF 线程执行；输出无句柄的不可变像素和描述信息 |
| Cache Manager | `lookup(key)`、`admit(result)`、`setBudget`、`trim`；`stats` | CPU 缓存在调度线程；GPU 缓存在场景图所属线程，不共享 QSG 指针 |
| Scene Graph Renderer | `setPresentation(snapshot)`、`updatePaintNode`、资源失效处理 | QQuickItem 属性在 UI 线程，节点与纹理按 Qt 渲染生命周期管理 |
| Annotation Engine | `begin/update/commit/cancelGesture`、`apply(command)`、`undo/redo` | UI 线程模型；稳定标注 ID、页面索引、修订号；输入预编辑不直接持久化 |
| Storage Manager | `scheduleSave(snapshot)`、`load(identity)`、`export(snapshot,path)`；`saved/failed` | 文件线程写入值快照；PDF 导出阶段回到唯一 PDF 线程 |

公共数据契约至少包含：

| 类型 | 内容 |
| --- | --- |
| `DocumentSessionId` | 单调递增或唯一 ID；重新打开同一路径也生成新会话 |
| `PageInfo` | 零基页索引、有效页面边界、MediaBox / CropBox、旋转、单位归一信息及验证状态 |
| `ViewportState` | 逻辑像素视口、滚动偏移、缩放、DPR、布局修订、锚点 |
| `RenderKey` | 会话、页面、底图修订、分辨率档位、旋转、图块范围和渲染选项；标注修订不进入底图 key |
| `RenderRequest` | key、需求序号、优先级、取消标记、预计像素字节数 |
| `RenderResult` | key、需求序号、图像、有效覆盖范围、stride、格式、耗时、完成/失败状态 |
| `TextSnapshot` | 页面字符与可复制字符串映射、页面坐标字符框、阅读顺序信息、提取错误 |
| `AnnotationSnapshot` | schema 版本、文档身份、页面标注、字体引用、文档修订号 |

缓存 key 表示内容身份，需求序号表示当前展示意图，不能混为一谈。旧视口结果若 key 仍有效且属于当前需求，可复用；旧会话结果一律不可展示。

## 6. 线程模型与退出

| 执行域 | 工作 | 不允许的操作 |
| --- | --- | --- |
| UI / 主线程 | QML、交互、模型、视口、调度、CPU 缓存索引 | PDFium 调用、同步等待 PDF、整本文件读入或大快照序列化 |
| PDF 专用 QThread worker | 引擎初始化、文件读取回调、页面元信息、渲染、文本、导出和所有原生析构 | 操作 QML 或 QSG；在其他线程释放 PDFium 对象 |
| Qt Quick 渲染执行域 | 快照同步、节点、纹理、提交 | 访问 PDFium、读文件、等待后台解码 |
| 文件工作线程，阶段 7 引入 | 身份校验、快照序列化、原子写入和恢复读取 | PDFium 调用或回写 UI 模型 |

Qt 的实际渲染循环依平台和配置而异，不能假设一定有独立渲染线程。自定义图元仍按 Qt 的同步点与资源规则编写 [S3]。在 `updatePaintNode` 只同步已有数据，禁止解码、文件 I/O 或长任务。

PDF worker 每次只运行一个 API 调用或一个渐进渲染时间片。不要一次投递上千个不可重排的 queued slot：调度器保留有限待处理队列，worker 完成后请求下一项；可取消状态使用不依赖 worker 事件循环立即响应的标志。

单个 PDFium API 仍可能长时间运行。渐进渲染提供暂停/继续和清理入口 [S4]，但不保证页面解析、图片解压或保存均可抢占。阶段 0 测量此限制；第一版至少保证 UI 流畅及不显示过期结果，不能声称所有渲染都能即时中止。

退出流程：冻结新请求 → 异步完成或报告待保存修订 → 标记会话失效并取消排队任务 → 在 PDF 线程清理渐进状态、文本页、页面、字体、文档 → 销毁 PDFium → 停止 worker → 按 Qt 生命周期释放图形资源。UI 可显示关闭状态，但不调用阻塞等待来掩盖长任务。无法安全强杀库调用；超时应记录并保留恢复数据。

## 7. 文档打开、布局与虚拟化

1. 窗口可交互后发起打开；使用本地文件按需读取，不将 GB 文件复制成内存数组。
2. 先返回页数及首页必要元信息并请求预览；其余尺寸分批读取，允许被可见页任务打断。
3. 维护轻量页面几何索引；未知尺寸使用估计值，更新时保持当前页面和页内锚点，避免滚动跳跃。
4. 通过页面范围索引查找视口相交页；只为可见及配置化邻域实例化页面图元。几何元信息可为 O(页数)，位图、文本页句柄和纹理不能随总页数无界增长。
5. 滚动与缩放用布局变换即时响应。大坐标滚动在视口附近重定位图元坐标，避免长文档中图形浮点精度损失。

阶段 3 比较受控的自定义页面宿主与 Qt Quick 列表方案对变高页面、锚点和资源回收的效果，再定实现；不用全页 `Repeater` 创建整本控件。全局百分比缩放和适应页宽先提供，触控板手势按平台验证。

文件路径和回调必须验证中文、空格、长路径、只读文件和大文件偏移。对于 Windows 上 `unsigned long` 大小导致的接口边界，按锁定版本审查；不宣称支持无限文件大小。损坏、受密码保护或权限受限的文档返回明确状态，第一版不增加复杂解密或表单功能。

## 8. 调度、清晰度和内存预算

优先级：关闭/取消等控制请求 → 当前缺失的可见预览 → 可见页目标分辨率及主动文字选择 → 邻近预加载 → 缩略图或非关键元信息。优先级内保留公平性，防止长时间饿死控制和保存任务。

每次需求变化重算所需 key，去重、合并、删除过期排队任务；在途结果交付前重新校验。静止后的清晰化使用延迟与分辨率档位防抖，所有参数集中配置并由实验确定。

初期以有上限的整页预览建立正确链路；在高分辨率整页超过单任务预算或设备纹理限制时，选择图块或降低预览分辨率。图块使用一致栅格原点、裁剪和边缘重叠，避免接缝；分块不保证 PDFium 内部只解压对应图片区域，必须测量实际 CPU 与内存。

CPU 与 GPU 分别采用预算化 LRU，另设在途、待上传、文本和历史命令预算：

```text
应用可控像素驻留 = CPU 缓存 + worker 在途 + 待上传 + 被展示快照引用的图像
GPU 受管估算 = 纹理分配 + 替换时旧新纹理重叠 + 待安全释放纹理
总进程内存还包括 PDFium 内部、Qt、字体、标注及驱动，不能用缓存计数代替
```

先预留预计字节再分配，失败时降分辨率/停止预加载/回收；可见资源被 pin 时也计入预算，不能把 pin 解释为无限超额权限。回收未使用资源后仍无法满足，应降低清晰度并报告。纹理上传每帧限额，防止后台突发结果拖慢一帧。

缓存释放时区分从索引移除、所有引用释放、GPU 延迟销毁三种状态。预算数值在阶段 0 记录候选参数及测量结果，阶段 3 再确认默认值。

## 9. 场景图与图像格式

PDFium 输出应用持有缓冲区，worker 渲染完成后关闭 bitmap 包装，图像作为只读结果跨线程传递；具体可否直接包裹 QImage 取决于 stride、字节序和 alpha，阶段 0 用色卡和透明样本验证。必要的一次转换应记录，不能强行将不匹配格式重解释。

渲染侧通过 `QQuickWindow::createTextureFromImage` 等公开路径创建纹理。节点或专用渲染线程缓存明确拥有纹理，禁止同一纹理被多个 owner 重复删除。UI 仅接收统计快照，不持有纹理指针。窗口隐藏、切换屏幕、场景图失效后支持由 CPU 数据重建。

节点树回收和 `releaseResources()` 的执行条件不同，不能在 UI 回调直接删除渲染资源；依 Qt 规则安排清理 [S3]。先使用内置纹理节点和矩阵变换；没有测量证据时不引入自定义 shader 或直接 RHI 资源操作。

## 10. 页面坐标与显示层

持久化空间为未应用阅读器滚动、缩放和视图旋转的 PDF 页面空间，以 PDFium 所选版本返回的有效几何为准；不把 CropBox 左下角强制当作所有文档的 `(0,0)`。常见页面 x 向右、y 向上；Qt 页面图元 x 向右、y 向下。记录原始边界、`/Rotate`、非默认 `/UserUnit` 等信息如何归一；不能把所有文件都假设为 1 单位 = 1/72 英寸。

对列向量定义：

```text
viewportPoint = T_scroll × T_layout × S_zoom × R_page × C_page × pdfPoint
devicePoint   = S_DPR × viewportPoint
pdfPoint      = inverse(M_pdf_to_viewport) × viewportPoint
```

`C_page` 包括有效裁剪、单位归一和 y 翻转；`R_page` 包含页面自身旋转和视图旋转的去重组合及平移补偿。布局和命中使用逻辑像素，DPR 只决定栅格分辨率。字体大小、笔宽与笔迹点保存在页面空间。

在 worker 中用 PDFium 的 PageToDevice / DeviceToPage 对照检查自有矩阵 [S1]，不在 UI 调用引擎。覆盖非零原点、负边界、混合尺寸、0/90/180/270 度、非默认单位及 DPR 1/1.25/1.5/2。纯矩阵往返误差目标 ≤ 1e-6 页面单位；与整数设备坐标 API 的比较允许 1 设备像素舍入误差。

阶段 0 观察：当前 PDFium 对 UserUnit=2 的样本仍返回 570×780 页面单位，而 MuPDF 的物理显示尺寸翻倍。故不能把 PDFium 的 width/height 直接解释为已归一的物理 points。持久化保留原始 PDF 页面单位，用 worker 生成的坐标变换基底作 UI 映射；物理尺寸/字号需明确 UserUnit。现阶段仅验证原始坐标添加内容并保留 UserUnit 的导出一致性，没有实现完整产品 PageInfo 归一器。CropBox 省略时回退 MediaBox，不能把合法文档报错。

每页显示层由下至上：PDF 底图 → 原生文字选择高亮 → 笔迹与非编辑文字答案 → 当前文字编辑器及选择手柄。文字和笔迹相对顺序由稳定 z 顺序定义，导出遵循同一顺序。

QML 编辑器只为活跃编辑项及必要可见项创建，其他文字使用轻量显示。统一 `TextLayoutSpec` 记录字体、字号、宽度、行高、基线、换行和方向；显示和导出共享排版定义，不能假设 PDFium 与 Qt 的文本排版天然一致。

## 11. 文字选择与输入仲裁

原生文字提取基于字符位置和 Unicode 映射 [S5]。字符索引不一定等于 QString 的 UTF-16 索引，必须处理代理对、连字、空白、裁剪区外文字和阅读顺序；没有文字层就不提供虚假选择区域。先保证标准横排及跨行/跨页复制，复杂布局记录限制，不能以 OCR 补范围。

| 上下文 | 按下 / 拖动 / 释放行为 |
| --- | --- |
| 已有活跃编辑器 | 原生文本编辑、IME、选区优先；全局单字母快捷键禁用 |
| 画笔模式 | 页面内采样笔迹，取消则不提交；不创建文本框 |
| 橡皮擦模式 | 命中笔迹，整个手势形成一个可撤销删除命令 |
| 选择模式 | 原生文字命中后拖动选择；空白拖动按手势规则滚动 |
| 输入/练习模式 | 已有答案优先命中；原生文字命中并拖动进入文字选择；空白处释放且未超拖动阈值才创建答案 |
| 触控板、滚轮或平台滚动手势 | 交由视口，滚动不因空白点击候选而创建输入框 |

中文预编辑属于编辑器临时状态，提交后才进入标注模型；输入时 Ctrl/Cmd+Z 优先交给当前编辑器，提交结束后由标注历史管理。移动框、完成笔迹、擦除分别作为一条历史命令，编辑输入按事务合并；历史必须有预算，模型数据不因历史淘汰而消失。

## 12. 本地保存、恢复与导出

初步保存到应用数据目录的文档工作区，不要求原 PDF 目录可写。文档身份包含规范路径、大小、修改时间与分段指纹；分段指纹只是候选匹配，首次后台完成全内容散列后建立强校验。打开不等待全文件散列，元信息或指纹不一致时不得悄悄将答案套到新文档；先隔离并提示重新关联。原文件被移动时可在用户重新选定后用强校验匹配。全文件散列在文件线程低优先级执行，不与首屏抢占磁盘。

快照含 schema 版本、身份、页面信息、稳定标注 ID、PDF 坐标、文本样式、笔迹及修订。文件线程序列化不可变快照，写同目录临时文件后原子提交，保留上次有效版本；平台断电持久性需独立验证，原子重命名不等于已保证断电不丢数据。

去抖自动保存加最大未保存时间，具体参数实验确定；状态区区分“已编辑、保存中、已保存、失败”。只按实际落盘修订更新状态，旧保存完成不得覆盖新状态。损坏或较新 schema 只读保留，不用空数据覆盖。大快照的复制、序列化及恢复不能回到 UI 阻塞执行。

导出基于一个确定的已提交标注快照，在唯一 PDF 线程打开独立的原文档会话，添加文字/路径内容，生成内容并保存新文件。候选 API 来自 `fpdf_edit.h` 与 `fpdf_save.h` [S6]。不直接变更阅读会话，不整本栅格化；保留底图与原文内容，新增对象作为练习结果固化，不承诺第三方阅读器能再次编辑这些答案。

字体与 Qt 排版差异是阻断风险：阶段 0 必须验证可分发/可嵌入字体、中文及拉丁文、组合字符、基线、换行、透明度和旋转。必要的受控字体与 glyph 布局方案要先评估授权和复杂度；不得静默换成图片或轮廓而声称文字导出已正确实现。

导出为独立操作，允许用户继续编辑，完成时注明导出修订。采用分页面生成以便在调用之间让出执行；单次保存可能长时间独占 PDF worker，先如实提示并测量，不能用第二条 PDF 线程绕过约束。目标与原文件通过规范路径及文件身份检查，防止硬链接/别名覆盖；先写目标目录临时文件，完成并复核后提交。已存在目标应经明确覆盖操作处理，任何失败均保留原 PDF 与练习快照。

## 13. 风险清单与前置门槛

| 风险 | 验证方法与完成门槛 | 时点 |
| --- | --- | --- |
| Qt / PDFium 二进制与许可证 | 固定版本、ABI/CRT、架构、构建配置、通知清单；来源和校验值可追溯 | 阶段 0，产品集成前 |
| PDFium 非线程安全、回调与析构 | 所有调用记录线程 ID，打开/取消/关闭压力实验，无跨线程释放 | 阶段 0，后续持续回归 |
| Scene Graph 资源生命周期 | D3D11 / Metal 真机色卡、透明度、隐藏重显、销毁重建，无失效访问 | 阶段 0，两平台分别验证 |
| 首页解析 / 内存尖峰 | 实际大扫描 PDF，记录打开、首像素、高清完成、引擎内部内存 | 阶段 0，参数调优延至阶段 3 |
| 取消不能抢占解压 | 长页渲染中切换目标，测量 worker 重新服务延迟 | 阶段 0；必要时评估渐进/分块 |
| 非标准页面坐标 | 旋转、裁剪、单位、高 DPI 对照样本和导出回读 | 阶段 0 定约定，阶段 5 完整回归 |
| 中文与字体导出 | PDFium 写入真实答案，至少两个独立查看器检查，重开提取及位置校验 | 阶段 0，未解不能宣布技术路线通过 |
| 本地恢复可靠性 | 写入中断、磁盘满、旧快照与格式版本实验 | 阶段 0 小验证，阶段 7 完整实现 |
| 依赖平台缺失 | 硬件/runner 可用性及实际构建报告 | 未执行平台保持待验证，不算通过 |

可延后：图块最优尺寸、缩放档位、LRU 参数、方向预加载、笔迹细分与批次优化、复杂 shader。不能延后：许可证路径、线程所有权、基本图像正确性、坐标契约、导出可行性和真实构建链。

## 14. 官方资料与证据边界

以下资料于 2026-10-15 查阅。它们支持 API 约束及验证方向，不构成本项目已验证或已合规的结论。阶段 0 将引用替换或补充为选定版本/提交的永久链接。

- [S1：PDFium fpdfview.h，线程、生命周期、坐标与文件接口](https://pdfium.googlesource.com/pdfium/+/refs/heads/main/public/fpdfview.h)。
- [S2：Qt Quick Scene Graph 默认渲染器与 RHI](https://doc.qt.io/qt-6/qtquick-visualcanvas-scenegraph-renderer.html)。
- [S3：QQuickItem 场景图同步与图形资源处理](https://doc.qt.io/qt-6/qquickitem.html)。
- [S4：PDFium 渐进渲染接口](https://pdfium.googlesource.com/pdfium/+/refs/heads/main/public/fpdf_progressive.h)。
- [S5：PDFium 文本接口与字符位置](https://pdfium.googlesource.com/pdfium/+/refs/heads/main/public/fpdf_text.h)。
- [S6a：PDFium 编辑与字体接口](https://pdfium.googlesource.com/pdfium/+/refs/heads/main/public/fpdf_edit.h)，[S6b：保存接口](https://pdfium.googlesource.com/pdfium/+/refs/heads/main/public/fpdf_save.h)。
- [S7：PDFium 上游构建说明](https://pdfium.googlesource.com/pdfium/+/refs/heads/main/README.md)。
- [S8a：Qt 授权概览](https://doc.qt.io/qt-6/licensing.html)，[S8b：Qt LGPL 注意事项](https://doc.qt.io/qt-6/lgpl.html)，[S8c：PDFium LICENSE](https://pdfium.googlesource.com/pdfium/+/refs/heads/main/LICENSE)。

## 阶段 2 实现契约（2026-10-15）

本轮用户授权阶段 2；macOS 执行延至完整项目完成后。正式应用沿用阶段 0 的 Qt 6.8.3 与 PDFium 157.0.8100.0，不增加第三方依赖。

`ShellState` 兼任当前 Document Manager 的 UI 门面，持有唯一 `PdfWorker` 的专用 QThread。QML 仅接收状态、页数、页码、页面比例与不可变 QImage；PDFium 句柄不离开 `src/pdf/pdfworker.cpp`。worker 按需初始化库，通过 QFile 只读随机访问回调支持 Unicode 路径，持有文件和文档直至关闭/切换。页面和位图使用 RAII，位图借用 QImage 缓冲，只在调用期间有效；缓冲发布后不再修改。

线程安全 latest-only 邮箱只保留一个待执行需求；需求含 session、revision、路径、零基页码与像素宽度。UI 开关文件递增 session，页码/宽度变更递增 revision；worker 在阶段边界检查原子 revision，UI 在接收时再次检查两者。PDFium 的同步调用不能抢占，取消表示排队需求替换和过期结果丢弃。页面信息仅针对当前页；预览宽 480，随后目标宽，单张最多 64 MiB、边长最多 8192（超大比例页面降低分辨率并明确报告）。不实现阶段 3 的多页缓存/调度。

`PageItem` 在 GUI 线程接收 QImage，在 updatePaintNode 同步阶段生成场景图纹理；节点拥有纹理，销毁和失效后重建均在 Qt 渲染执行域。尺寸变化只调整矩形，不重复上传；图像版本变化才替换纹理。逻辑尺寸由已含 PDF 固有旋转的宽高比例决定，目标像素宽考虑 DPR。此阶段只显示 PDF 内容，不建立标注坐标转换。

关闭窗口先拒绝 close 事件，标记 shutdown、停止接收需求、使在途结果失效；worker 清理页面/文档/文件/库后退出线程，finished 再允许关窗。析构的 wait 仅是异常离开事件循环时的资源安全兜底，正常窗口关闭不在 UI 同步等 PDF。

## 阶段 3 实施契约（2026-10-15，先设计后实现）

本轮授权仅阶段 3，macOS 实机验证按用户安排延后。沿用固定依赖。

- `ReadingModel : QAbstractListModel` 负责页面几何、可见邻域及 CPU 图像 LRU。几何初始估计为 612×792 pt，PDFium 专用线程分批（最多 32 页或 4 ms，单个 API 不可抢占）读取实际尺寸；已渲染页面立即修正。前缀位置索引和二分查找确定范围。元信息修正、缩放和窗口宽度变化保持页内相对位置锚点。
- `ShellState` 负责需求调度；先当前可见页预览，再目标分辨率，最后相邻页和空闲元信息。最多一个待处理 worker 请求，每次最终结果由 GUI 消费后才发下一个；视口失效替换邮箱并丢弃过期结果。失败页在当前需求内不重复调度。
- QML Flickable 处理滚轮、触控板、滚动条；Repeater 只实例化模型返回的可见页和前后各一页，不按文档总页数创建组件。页面缩放复用既有纹理；短定时器合并高频视口需求。
- 默认 CPU 图像预算 128 MiB、活跃纹理像素估计预算 64 MiB。pin 页面也计入 CPU 缓存；不保留模型外独立像素副本。GPU 预算按活跃页数量分摊，超限采用动态分辨率。每次最多一张图像发布，上传增量不超过单页额度；保留旧纹理的替换过程另预留 64 MiB。worker/结果另预留最多两张单页额度（预览及目标），不把图像预算误称进程内存或实测显存。PDFium 内部缓存、驱动分配及 Qt 资源延迟销毁单独以系统数据观察。
- 参数集中在 `ReadingConfig`。使用成熟公开 Qt API，不直接访问 RHI 私有对象。CPU LRU 释放未 pin 页面；活跃纹理随 delegate/图像失效在 Scene Graph 线程销毁。高 DPI 使用物理像素需求；每张图像最多 64 MiB、8192 边长。
- 测试覆盖几何、锚点、LRU/预算、长距离导航、快速反向、换文档/关闭、低预算和真实 D3D11 窗口。30 分钟压力测试独立可重放，产物存 `benchmarks/results/<run-id>/`。目标 60 FPS 需实际帧分布，不从 worker 耗时推断。

### 阶段 3 实现补充

- `ReadingModel` 不接触原生 PDFium 句柄；UI 线程持有尺寸表和前缀位置，活跃行是连续区间。增删区间边缘而保留交集的 delegate；`PageItem::present` 比较 QImage cacheKey，普通滚动不因重新绑定同一图像而上传纹理。
- 估计尺寸不是已读取的真实几何。`FPDF_GetPageSizeByIndexF` 来自锁定包 `include/fpdfview.h:784–796`；加载页的实际宽高优先修正。每批最多 32 页或在单次 API 返回后超过 4 ms 即让出；复杂页树的单个读取仍不能抢占。前缀表更新为 O(N)，可见范围查询 O(log N)，不为约千页预先引入复杂树索引。
- GUI 对高频 contentY 变化每约 16 ms 节流采样，持续输入不会延后到停止才上报；DPR 绑定变化、窗口尺寸及缩放也更新需求。缩放范围 25%–400%，以视口顶部的页码和页内比例为锚点；横向溢出可滚动。未提供鼠标指针中心缩放或用户新增页面旋转。
- 正式视口中每个 worker 请求只发布一张图像：可见缺图页预览→可见页目标→邻页；下一请求在 GUI 接收 requestFinished 后延时发出。单页兼容测试入口保留阶段 2 的预览+目标双事件，因此在途保守预留两张。取消直接替换 revision 并清空邮箱，不通过关闭文档实现。PDFium 同步渲染未改为底层可抢占。
- CPU LRU 包含活跃 pin，GPU 像素估算为活跃图像总和。活跃数量增加导致单页额度下降时，移除超额图像并重新请求较低分辨率，不在 UI 同步缩小大图。缓存内不同时保留同页多个档位；低档图在缩放时可暂时复用，目标图到达后替换。邻域前后各 1 页；暂不实现分块，动态分辨率是本阶段采用的超大页策略，因此没有分块接缝。
- 缓存统计以可见需求范围或分辨率变化及显式跳页为查找事件，区分精确命中、可复用低档命中和缺图；renderJobs 单独统计，不拿渲染任务数当缓存 miss。无独立 GPU LRU，只有有预算的活跃纹理驻留；恢复资源时从 CPU 缓存重新上传。
- 默认受管图像驻留 ≤128 MiB，活跃纹理像素估计 ≤64 MiB，图形资源替换另预留 64 MiB；worker/排队结果保守预留 2×单页额度（最多 128 MiB）。这些是独立领域的上界口径，CPU 隐式共享图像不重复计费。系统进程/GPU 计数另采样，不把这些预算合称总内存上限。
- 后续阶段继续基于实际页面几何建立文字和标注坐标；本阶段的逻辑布局不等同于完整 PDF 页坐标转换接口。

- 调度定时器同样采用节流：已有单次回调排队时，连续 viewport 更新不重置其截止时间；只使 worker revision 失效，由该回调读取最新需求。4 ms 连续上报的真实 ShellState 回归要求在不中止输入的情况下取得页面，避免把“停止滚动后才开始渲染”当成合格背压。

- 同一活跃范围内普通滚动不发 model role 通知；几何重建只通知 Top/PageWidth/PageHeight，缓存超额清除和新图分别通知 Pixels。避免在 PageItem 已跳过重复上传后，仍通过 QML var 反复传递同一图像。行为用 QSignalSpy 与 model tester 验证，性能收益以真实 A/B 数据为准。

## 阶段 4 实施契约（2026-10-15，先设计后实现）

用户授权阶段 4；macOS 实机检查延至项目完成后。文字选择独立于底图，不增加依赖，不进入阶段 5。

- 唯一 PDFium worker 增加按页文字快照任务，与渲染共用单槽邮箱、session/revision 和关闭顺序。每次只加载一个页面/文字句柄，RAII 在 worker 释放；不可变快照携带 PDFium 字符索引、Unicode 及归一化显示字符框，UI 不触碰引擎句柄。
- PDF 原生字符框经 FPDF_PageToDevice 的同一固有旋转/CropBox 变换映射到左上原点、向右/下的 [0,1] 显示坐标；高精度虚拟设备尺寸避免随 DPI 舍入，显示时再乘逻辑页面尺寸。裁剪区外字符不参与命中/复制；换行保留 PDFium 原生顺序，不推断多栏阅读顺序。
- 按需读取可见邻域及当前跨页选区；文字快照总预算 16 MiB，单页字符上限 65536、跨页最多 128 页。超限明确反馈，不静默截断。非活动且非选区快照优先释放；无整本文字句柄缓存。
- 左键拖动选择，滚轮/触控板及滚动条继续阅读；拖到视口上下边缘定时滚动扩选。空白单击清空，Esc 清空，平台标准 Copy 快捷键及复制按钮输出 Unicode 纯文本。跨页用换行分隔；未就绪/失败选区不允许复制旧内容。缩放只重投影字符框，不重新渲染底图来显示选区。
- Windows 自动化验证真实 PDF 中英、跨行/跨页、正反选、旋转/CropBox/UserUnit、Unicode、扫描空页、剪贴板、会话失效与资源归零。复杂排版按 PDFium 字符流，无法恢复缺失的 ToUnicode 映射。

### 阶段 4 实现补充

`TextSelection` 在 GUI 线程持有只读 `TextSnapshot`，不保存 PDFium 句柄。原生字符索引保留一对一位置，Unicode 值按实际返回的 UTF-16 代理项或完整 Unicode 码点拼接；同框的连字展开/组合字符/代理对在选区边界作为整字形处理。CRLF 统一为 LF，跨页额外插入 LF。裁剪区外字符不输出，PDFium 生成的 CR/LF 可保留。旋转后的流顺序可能改变，未自行引入阅读顺序重排。使用锁定包 fpdf_text.h 的 CountChars/GetUnicode/GetCharBox 和 fpdfview.h 的 PageToDevice 公开接口；[固定 PDFium 提交的接口](https://pdfium.googlesource.com/pdfium/+/f51279699cb59754d1f49aef10eb8e825fe56532/public/fpdf_text.h) 为依据。

调度顺序为缺图可见页预览→按需文字→图像精化/邻域→空闲元信息。文字任务失败标志与错误类别分离，加载页失败同样缓存为文字失败，避免持续重试。文字结果更新实际页面几何；只有相同 session/revision 才接收。选择改变只更新选区几何，不使已有底图失效。已知空白的鼠标按下拒绝接管，Flickable 继续拖动；快照尚未到达时先保留手势，异步命中。文字按下停止惯性滚动。

缓存保留活跃邻域和当前选区，退出两者后释放，不缓存整本。16 MiB 指快照字符数组实际 capacity 和对象/错误字符串计费，不代表进程总内存。额外在途页快照最多约 4 MiB（65536×64 bytes，本机 sizeof）、选中文字 UTF-16 至多约 1 MiB，以及 Qt 容器/信号/剪贴板副本另计。超预算存失败状态并清空选区，不输出截断文本。选区高亮用独立 SelectionItem 三角形批次；相同字形框合并，SG 拥有并释放 geometry/material。全快照字符数决定高亮几何上界，6×8 bytes/字形，在本机 16 MiB 快照预算下至多约 12 MiB 顶点数据（仅活跃页上传，替换另有临时驻留）；这不属于阶段 3 的栅格纹理 64 MiB 预算，也不等于实测 GPU 内存。

## 阶段 5 实施契约（2026-10-15）

用户授权本轮完成阶段 5，macOS 延后。新增 `PageGeometry` 值类型，由唯一 PDFium worker 在加载页面后用公开 DeviceToPage 取得归一显示空间到原始 PDF 空间的双精度仿射基底；GUI 仅作矩阵运算。原点/方向来自有效 CropBox/MediaBox 和固有 Rotate，不假设零原点；保留原始页面单位，UserUnit 不擅自换算为物理 points。

`AnnotationModel` 在 GUI 线程持有带 UUID 的文字标注，记录 page、PDF 原始 anchor、局部右/下单位向量、局部宽高、字体族、字号、颜色及已提交文本。局部坐标在创建时沿显示页面的右/下方向，字号和框尺寸以原始页面单位计；投影只在显示时乘页面逻辑尺寸，不计 DPR。未来导出必须复用这些轴与排版契约，不能把锚点当成 PDF 左下文字基线。布局采用 Qt PlainText、零 padding、左上对齐、固定宽度自动换行、系统字体回退；高度随内容扩展，页面边界裁剪。当前系统字体无嵌入/跨设备字形一致性承诺，字体导出继续留在阶段 7。

模型全量值数据与显示行分开，只有活跃页面上的标注建立编辑器。草稿中的已提交字符实时进入数据快照，IME preedit 只由 TextEdit 持有；焦点离开/切换标注/页面退出活跃范围时结束一次编辑事务。TextEdit 焦点内标准 Undo/Redo 作用于当前文字；焦点外模型历史按一次编辑、创建、移动、删除事务撤销/恢复，阶段 6 扩展笔迹统一历史。空文字离开编辑后删除。历史有数量上限，不提前接入磁盘保存。

重做模式（2026-11-28）：`AnnotationModel` 另持有按页的显示遮罩（创建序号水位，只影响显示行、`displayStrokes` 和各命中路径，不进入快照与历史）以及归档轮次 `QList<PracticeRound>`。开始新一轮、全书新一轮、恢复、删除各为一条撤销命令，命令与轮次共享隐式共享的条目列表；对照叠加由 `InkItem.overlay` 和只读 Text 显示，不触发 PDF 渲染。快照与 schema 2 规则见 [STORAGE_FORMAT.md](STORAGE_FORMAT.md)。

输入优先级：已有标注编辑/移动柄 > 原生文字拖选 > 空白单击创建；空白拖动用于滚动；页间隙不创建。输入模式允许在原生文字上创建，选择模式禁止空白创建，自动模式按命中分流。Esc 完成编辑/清除选区；Ctrl+Enter 完成编辑；Ctrl+Delete 删除整框（普通 Delete 在编辑器内删除字符）；Ctrl+Shift+A/S/T 切换自动/选择/输入，避开文本输入中的字母快捷键。焦点变换前请求 Qt 提交 IME，文档关闭/换文档重置输入法并清空会话标注。阶段 5 数据仅内存有效，UI 明示未保存。

验证计划：真实八页旋转/CropBox/UserUnit 样本与 PDFium 坐标对照、矩阵往返 <=1e-6 原始单位；GUI 鼠标建框/移动/选字、键盘中英/粘贴/局部撤销、QInputMethodEvent preedit/commit/cancel、焦点/虚拟化恢复、缩放/窗口/DPI 投影、编辑不增加 renderJobs、会话清理。物理跨屏和 Windows 拼音候选窗保留人工边界，不用事件注入冒充系统 IME 实测。


### 阶段 5 实现补充

自动模式用 TapHandler 的 DragThreshold 被动手势确认空白单击，已知空白按下仍交给 Flickable，避免阻断拖动；采用 scenePosition 转内容坐标，消除内容滚动偏移的重复计算。已有文字框获得焦点时优先进入该编辑器，不创建背景标注。模型主动结束且编辑器原有 activeFocus 时才将焦点还给页面快捷键层；自然切换到页码输入/其他标注时保留用户选择的焦点。可见邻域成员或顺序变化不终止仍活跃的编辑，退出活跃范围前提交 IME。

`AnnotationModel::snapshot()` 返回可独立持有的纯值 QList<TextAnnotation>（Qt 字符串隐式共享），不含 QObject、编辑器和 PDFium 句柄；只含已提交字符，未接磁盘持久化。每个命令持有至多一个标注的 before/after，最多 256 条撤销历史；重做会在新的提交后清空。此数量上限不是进程内存总预算，用户标注与超长文字不属于 PDF 位图缓存预算。局部编辑器 undo 栈由 Qt 管理，离开/虚拟化后用模型事务历史恢复，不能宣称保留逐键撤销栈。

版式以原始单位的固定宽度、字号和局部右/下基底记录；TextEdit 保持原始单位布局，整层按页面逻辑尺寸 scale，避免缩放舍入改变换行。当前页面固有旋转不可在阅读器内修改，显示局部轴始终对应创建时页面朝向；未来用户视图旋转若增加，必须将整个局部框共同投影。UserUnit 的物理字号、字体嵌入与 PDF 最终文字基线排版待阶段 7 实际导出验收，不能只由本轮视觉推断。

API 依据：锁定包 `.deps/pdfium-win/include/fpdfview.h` 的 DeviceToPage 注释/签名；Qt [TextEdit](https://doc.qt.io/qt-6.8/qml-qtquick-textedit.html)、[QInputMethodEvent](https://doc.qt.io/qt-6.8/qinputmethodevent.html)、[TapHandler](https://doc.qt.io/qt-6.8/qml-qtquick-taphandler.html)。实际 SDK 为 6.8.3，在线 6.8 文档可能显示更新的补丁号；未采用新版本专属 API。


## 阶段 6 实施契约（先设计后实现）

本轮授权阶段 6，Windows 验证，macOS 留至项目完成后。所有标注仍仅在内存，阶段 7 未实施。

- AnnotationModel 扩展纯值 InkStroke（UUID、page、创建顺序 order、原始 PDF 点列、原始单位线宽、颜色），与文字共用 delta 历史。snapshot() 保持文字接口，inkSnapshot() 提供笔迹快照；不含暂存手势。公开 beginInk/appendInk/endInk/cancelGesture 接口在 GUI 线程使用；一次画笔、整笔擦除或移动手势为一条命令。擦除用连续扫过的线段与笔迹胶囊相交，容差由逻辑像素转换为页面单位，不依赖采样点恰好碰中。
- 未提交笔迹与移动预览独立于已提交数据；擦除暂时移除命中笔迹，取消时原样恢复。工具、视口变换、页面切换、窗口失焦、失去鼠标抓取、Escape 和 undo/redo 均取消在途手势。绘制越出原页或视口即取消，避免离开后连出错误长线。触控笔通过 Qt tablet 事件共用同一输入路径，压力非验收前提。
- 历史最多 256 条，before/after 数据保守计费最多 16 MiB；新命令清空 redo，超限从最老 undo 淘汰，只释放历史，不删当前标注。单条笔迹最多 65536 点，超限取消并显示原因。用户当前标注总量不是此历史预算或图像缓存预算。
- InkItem 按活跃页面建立独立 QQuickItem，updatePaintNode 在 GUI 阻塞的同步阶段读取纯值数据，在渲染线程维护 QSGGeometryNode。线段三角形与圆端/连接构成笔迹，不使用平台宽线；每 128 段为一块，仅更新活跃末块，已完成几何复用。页面尺寸或移动变化才重建对应几何，页面退出邻域由场景图释放。仅使用 Qt 6.8 公共 API。
- InkInput 在视口最上层处理画笔/擦除/移动模式，阻止 Flickable 和文字编辑争抢；普通模式保持现有文字优先级。移动模式单击选中笔迹、拖动移动，Delete 删除，标准 undo/redo 走统一历史。颜色和线宽工具面向不透明笔迹，线宽以当前原始页面单位记录；UserUnit 物理尺寸在导出阶段明确处理。
- 验证模型 50 次混合历史往返、预算淘汰/分支、连续擦除命中、取消/边界、旋转坐标；真实 Qt 窗口鼠标/tablet 事件、工具快捷键、窗口失焦、DPR、PDF renderJobs 不增加；长笔迹记录单调时钟输入处理/帧提交代理与进程内存，不能冒充硬件输入到屏幕延迟。

API 依据：[QQuickItem](https://doc.qt.io/qt-6.8/qquickitem.html)、[QSGGeometry](https://doc.qt.io/qt-6.8/qsggeometry.html)、[QPointerEvent](https://doc.qt.io/qt-6.8/qpointerevent.html)；在线 6.8 文档补丁号可能高于本地 6.8.3，以 SDK 头文件为准。


### 阶段 6 实现补充

笔迹以创建序号排序，显示、命中、撤销恢复和场景图重建共用该顺序，UUID 仅作身份。选中笔迹以较浅颜色反馈；取消选择恢复原色。对已完成的笔迹复用几何，对活跃笔迹仅替换最后一个 128 点块并增加新块；线段连接包含圆盘，点按可形成圆点。不透明颜色避免三角形重叠造成透明度累积，第一版未提供压力或半透明工具。

历史按 points、QString、命令列表与笔迹列表的 capacity 保守重复计费，隐式共享不去重；16 MiB 是受管数据容量预算，不含分配器头、临时命令副本、当前标注、Qt TextEdit 局部历史或进程/GPU 总内存。超大单次文字事务超过预算时整条历史淘汰，当前内容保留。undo/redo 互转后也检查预算，不使 redo 绕过上限。

擦除时 displayStrokes 隐藏命中的笔迹，但 inkSnapshot 返回原始已提交状态；取消可恢复，完成才进入历史。绘制/移动预览不进入快照。滚动 contentX/Y 的 setter、布局、工具/颜色/粗细变化、失焦、抓取丢失均取消手势；新手势先停止惯性滚动。鼠标和窗口 tablet 事件送入同一数据路径，测试使用注入的 Qt tablet 事件，未代表物理设备通过。


## 阶段 7 实施设计（2026-10-15）

本轮授权阶段 7，Windows 验证，macOS 实机延期；阶段 8 不在本轮范围。

- `StorageWorker` 在独立低优先级文件线程执行全内容 SHA-256、版本化 JSON 编解码、锁与原子快照写入。`ShellState` 在 GUI 线程维护编辑/落盘修订、750 ms 去抖及 5 s 最长调度间隔；磁盘任务不回到 GUI。加载完成前只显示底图，禁止练习编辑，避免恢复覆盖新输入。关闭/切换先提交 IME、取消在途手势，异步落盘成功后再释放会话；失败留在原文档重试。
- 工作区按全内容散列寻址，移动同一文件可自动恢复，内容不同绝不套用旧答案。同内容副本共享工作区并由 `QLockFile` 排他锁定；这明确选择内容身份而非路径身份。存储在应用本地数据目录，不要求教材目录可写。修订号字符串避免 JSON 整数精度损失。
- `QSaveFile` 禁止直接写回退；先原子保存前一个有效版本为 `.bak`，再提交主文件。主文件坏时回退备份，先把损坏主文件重命名为唯一 `.corrupt-*` 证据；不能保留则只读。未来 schema 禁止覆盖。恢复只保证最后成功提交修订，去抖窗口和磁盘失败期间修改可能丢失。
- 产品开始随程序部署既有固定来源 OFL Noto Sans SC 静态字体；答案统一使用它，避免系统字体替代破坏导出版式和嵌入许可。`assets/fonts/OFL.txt` 同目录部署保留。尚不支持的字符在导出时明确失败。
- 导出快照以值复制固定修订，提交唯一 PDFium 线程。独立 `FPDF_LoadCustomDocument` 校验原内容散列；Qt Gui `QPdfWriter` 只生成透明矢量笔迹页，由 PDFium form import 合入原页面。`QTextDocument` / `QTextLayout::glyphRuns` 复用 TextEdit shaping、换行与基线，构建显式 ToUnicode/CIDToGIDMap，通过 `FPDFText_LoadCidType2Font` 嵌入完整已锁定字体，按连续基线用 `SetCharcodes` / `SetPositions` 写入原生文字，最后 `FPDF_SaveAsCopy`。不同 Unicode 可对应同一 glyph 而保留不同 CID，避免空格和组合字符的自动映射歧义。实测 Qt 6.8.3 Windows 应用字体经 QPdfWriter 走轮廓路径，因此不使用该路径输出文字。未引入新引擎或栅格化底图。Qt/PDFium 全部使用公开 API；PDFium form import 为锁定版本 experimental API，升级须回归。
- PDF form 矩阵使用页面 DeviceToPage 基底转换顶部原点、CropBox、固有旋转和 UserUnit；文字/笔宽仍为原始页面单位。显示层次保持笔迹在下、文字在上；两类内部保存创建顺序，恢复和导出共用该顺序。
- 导出临时文件位于目标目录，保存后在 PDF 线程回读页数，`QFile::rename` 提交且绝不替换目标；原文件、符号链接、硬链接及任意已有文件均拒绝。整个过程只读打开原文档。导出允许继续编辑，状态注明所导出修订。PDF 保存单次调用不可抢占，阅读任务可能等待，GUI 不等待。

API 依据：[QSaveFile](https://doc.qt.io/qt-6.8/qsavefile.html)、[QTextDocument](https://doc.qt.io/qt-6.8/qtextdocument.html)、[QPdfWriter](https://doc.qt.io/qt-6.8/qpdfwriter.html)，以及锁定 PDFium 包 `fpdf_ppo.h` / `fpdf_save.h` 的接口与所有权注释。在线 Qt 文档可能为更高补丁版本，以本地 6.8.3 头文件/实际构建为准。

保存格式、实际限制和恢复流程见 [STORAGE_FORMAT.md](STORAGE_FORMAT.md)。


## 阶段 8 窗口与发行增量

空窗口不实例化 DocumentView；第一次文档元信息就绪后通过事件循环加载，后续换文件保留控件实例并由模型虚拟化页面。这样避免首次启动创建整套标注工具，同时保持焦点、控件引用和视口生命周期稳定。Viewport 初次上报延后到组件创建完成之后，防止重入 Loader。只有页面模型/图像需求改变才触发 PDF 调度；线性图标使用既有 Qt Quick Shapes 的公开 PathSvg 接口，无 QtSvg 或第三方图标包。

保存与导出有独立可见状态，旧导出结果不遮挡新的自动保存错误。便携部署由 tools/package-windows.ps1/.py 完成；Qt/PDFium 继续动态链接，字体和许可文件按相对应用目录部署。产品运行路径不依赖构建机 SDK；开发机清理环境后的验证与干净系统验收严格区分。


## 2026-10-16：LinguaPDF 设计稿适配

界面规格和阶段依赖见 DESIGN_ALIGNMENT.md。保留原 PDFium 单线程和虚拟阅读核心；没有引入 Web UI 或联网运行服务。

- Main.qml 继续负责窗口和文件对话框；WorkspaceFrame 负责书架/阅读/生词本/导入导航，ReaderPane 负责阅读布局、工具和弹窗；DocumentView 保留页面及输入坐标层。文档切换保留阅读组件对象，防止过期 GUI 引用和重复构造。
- WorkspaceState 负责至多 100 个书架条目、5000 个词卡及书签和界面偏好。生词本复习（FSRS-6 简化调度、每日上限、例句提取与导出）见 [WORD_REVIEW.md](WORD_REVIEW.md)；2026-11-28 起文件为版本 2，读取版本 1 时迁移并在首次写入前备份为 `.bak`。library-v1.json 位于应用本地数据目录（测试可用 LANGLERN_WORKSPACE_DIR 隔离）。QSaveFile 在 Library storage 线程原子提交；读写均限 8 MiB，超限拒绝本次修改并保留可恢复版本。损坏文件保留，显式报错。练习答案仍走原 sidecar 流程。
- OfflineServices 的学习服务线程只处理已持有独立引用的 QImage、系统 OCR、只读 SQLite 查词和本地音频。OCR 词框以显示页面的归一化坐标返回，按单词点击，不伪造逐字符坐标；未写回原 PDF，也未声明 OCR 等于原生文本。会话切换使结果版本失效；底层识别未被立即中断。
- SAPI 使用独立 Offline speech 线程，原文朗读不会阻塞音频控制。停止朗读通过请求版本在 50 ms 检查间隔中触发清空。音频轮询仅允许一个在途任务；MCI 的 A–B 循环是约 300 ms 轮询精度，不是样本精确循环。
- 缩略图只取真实页面缓存，额外 CPU 缩略图预算 8 MiB，最大 216×300 像素；无缓存时显示页码，跳转后再生成，不批量渲染全书。
- 打开 PDF（资料库选择、快捷键、最近阅读、拖入）默认直接进入原版阅读；不创建扫描优化页或触发优化预览。扫描优化仅从阅读器文档菜单主动进入，取消返回阅读；选择“优化全部页并另存 PDF…”才执行转换。扫描优化从 PDFium 专用线程逐页获取图像，在同一工作线程处理与写入，最高 150 DPI/4096 边长。局部背景归一化减少阴影，线性对比度增强清晰度，投影搜索估计 ±3° 倾斜，边缘亮度阈值裁剪连续黑边。QPdfWriter 流式生成新的图像 PDF；提交前核验输入摘要、输出页数，拒绝已有目标。每页检查取消；处理期间 UI 继续响应，PDFium 不跨线程。
- 批改标记作为可导出的文本标注，ID 关联原答案；移动/删除答案与关联标记使用同一历史事务。它是用户的手动判断，不是自动评分。统计只计算实际文字答案、批改标记与笔迹，不猜测扫描教材题目总数。
- 中英界面使用 QTranslator 和随附 JSON 映射，QML 引擎 retranslate；本机后端状态中仍有原中文历史消息。中文 IME、原生选区与标注分层继续沿用既有实现。

Windows 原生学习后端尚未提供 macOS 对应实现。新建工作线程的退出会等待在途 OS 识别完成；该不可抢占调用的最坏耗时尚未用复杂教材量化。不要据局部测试宣布全部性能目标或双平台验收通过。


## 横向双页布局（2026-10-16）

阅读显示可在单页连续和横向双页连续之间切换。双页固定按1–2、3–4配对，从左至右，奇数文档的末页单独居中；每行顶部对齐，行高取两页最大高度。100%在双页模式表示适应整组页宽，切入双页自动适应整组，切回单页恢复此前缩放。切换保留当前页，左右页可各自选择、填写和手写。

ReadingModel集中提供每页left/top/height与二维pageAtPosition命中；模型增加pageLeft角色。可见范围及预加载按行计算，缓存沿用原预算。ShellState只通过该几何模型进行命中和归一化坐标转换；TextNote和InkInput使用同一每页left，不再假定所有页居中。页面PDF坐标、持久化及导出格式不变，PDFium仍在唯一工作线程。文字跨页拖选的逻辑顺序仍为原始PDF页序。

测试覆盖混合横竖页面、奇数末页、页间空隙、右页文字选择/文字答案/笔迹/擦除、切换及缩放、连续远跳与缓存预算。平台实测以本轮记录为准，不将Windows验证当成macOS实机通过。

## 2026-10-16 输入交互调整

`InkInput` 的窗口事件过滤器在阅读区域内优先接收右键按住/移动/释放，覆盖自动、选择、输入、书写、批改、点读和移动模式。右键使用现有整笔擦除事务，不改变当前工具；释放提交为一次可撤销操作。失焦、隐藏、布局或视口变化沿用取消并回滚机制。区域外右键保持原处理路径。左键和手写笔仍由当前工具仲裁。

新建答案以受控字体 “this” 的 advance 加 2 原始单位余量作为初始宽度；模型按已提交文字的字体 advance 向右扩展，限制在当前页面右边界。首次显式换行或到达页边界后 `widthLocked` 固定宽度，删除字符不会重新扩宽。Enter / Shift+Enter 插入换行，Ctrl+Enter（macOS Command+Enter）或 Esc 完成编辑。IME 预编辑只临时扩展显示宽度，不将未提交字符保存。宽度与锁定状态随标注事务撤销、恢复与持久化，缩放不改变原始单位版式；导出继续复用实际框宽。

本机验证：Windows 11 x64、Qt 6.8.3、MSVC 2026、Release，执行 `./tools/build-windows.ps1 -Test -Lint` 成功；CTest 8/8 通过（50.09 s），qmllint 通过。窗口测试覆盖所有输入模式及批改/点读下右键擦除、快速重复右键按住、失焦回滚、文本框上擦除、IME、手动回车、长文本粘贴至页边界与高度更新；模型/文件测试覆盖锁定状态、撤销重做和快照往返。日志见 `build/windows/tests/shell/{annotations,ink,storage}.txt`；macOS 实机与 sanitizer 本轮未执行，不作通过声明。

### 文本框悬停与手动调整

`TextNote` 仅对边框与手柄执行 140 ms 透明度过渡，文字本身不淡化。完成输入后鼠标悬停显示范围与四角手柄，上方移动柄整体移动；角点通过页面内临时矩形预览改变相邻两条边，释放后一次性调用 `AnnotationModel::resize`。模型负责有限值、最小尺寸与页面边界校验，保存 PDF 页面坐标、固定宽度及手动高度下限，文字高度用与导出相同的 Qt 文档排版计算。手动调整不缩放字体，不重新解码 PDF。尺寸、位置及关联批改标记的平移共同参与一次撤销事务。`minimumHeight` 作为 schema 1 可选字段，旧文件缺失时为 24，避免手动留白在后续输入时消失。Esc、失焦、隐藏、缩放、布局或滚动变化取消未提交的拖拽。

本机增量验证（同上 Windows 工具链）：`./tools/build-windows.ps1 -Lint` 构建及 qmllint 成功，随后 `ctest --test-dir build/windows --output-on-failure` 8/8 通过（50.64 s）；文字标注套件 10 项通过。新增窗口测试覆盖新建输入后立即悬停、四个角点实际鼠标拖拽、位置和尺寸撤销重做、Esc 取消、移动中缩放取消；既有鼠标编辑/移动与快捷键、IME、持久化和导出回归通过。模型验证页面约束、NaN 拒绝和手动高度保留，快照往返验证 `minimumHeight`。macOS 与 sanitizer 本轮未执行。

### 选中文字的格式浮窗

保留纯文字与独立的 UTF-16 格式区间（字号、颜色、粗体、斜体），不存储任意 HTML。QQuickTextDocument/QTextCursor 在 GUI 线程修改实际选区，保留编辑器原生输入法与局部撤销。模型快照持有纯值格式区间，恢复、尺寸计算和导出共用 Qt 文档排版；未选中文字不改变。浮窗挂到窗口 Overlay，避免被页面裁剪；工具按钮不抢输入焦点，靠近选区上下放置并约束到窗口。浅深色圆角面板、分组细线和轻阴影，不引入系统字体或新依赖。PDF 继续嵌入既有受控 regular 字体，粗体通过文字描边、斜体通过字形矩阵倾斜合成；按格式分组保留 Unicode 文本、字号和颜色，必须用真实导出文件验证。旧快照缺失格式区间时按原纯文字读取。

编辑器变更通过下一次事件循环同步，避免 IME 排版期间同步调整宽度造成重入；完成编辑、关闭、保存和导出前以 `textCommitRequested` 冲刷待同步内容。外部模型 `setText` 通知文字/格式角色；编辑器回写 `setEditorText` 不通知这两个角色，保留本地撤销栈。模型恢复期间以 `applyingModel` 暂停回写，恢复格式后清理待同步标记，防止未格式化的中间状态覆盖模型。格式缓冲区计入历史字节预算。自动扩宽仅测量显式换行前的首行，手动设定宽度继续固定。浮窗避开整框上缘及移动柄，避免多行选区挡住拖拽入口。

导出按字符位置稳定排序字形，避免字体/格式 run 的遍历顺序改变阅读顺序；按颜色、字号和粗斜体拆分原生文字对象。比较实际排版 face 与随附字体的 head/maxp 表，版本或字形不匹配时明确拒绝导出，不能把同名字体的 glyph ID 静默用于另一字体。只随附 regular 的合成粗斜体已在本机验证；未验收其他设备同名不同字体或 macOS 的显示一致性。

本机验证（2026-10-16）：Release 构建和 qmllint 成功；最终 CTest 8/8 组通过（54.33 s），其中文字标注 11 项通过，存储/导出 10 项通过、1 项大型文件检查因未设置 `LANGLERN_LARGE_PDF` 跳过。覆盖选区限定格式、连续更改与按钮状态、局部撤销重做、整框历史恢复、IME、外部仅颜色格式更新、带格式的真实磁盘快照往返、损坏格式拒绝及 PDF 导出。独立 PyMuPDF 回读实际输出，确认 22 号红色 Bonjour、18 号绿色中文、填充/描边粗体、倾斜矩阵、Unicode 文字和原文件散列，渲染后可见红/绿字形；检查了浅深色 UI 与导出页面。证据目录：`benchmarks/results/2026-10-16-text-format-verified-194015/`，包含窗口截图、PDF、回读图、测试日志和 `verification.json`。macOS、sanitizer 和大型扫描文件性能本轮未执行，不作通过声明。

2026-11-23 选择框：`CheckBoxes::detect`（`src/pdf/checkboxes.*`）在 PDF 工作线程上对每页一次的固定 2.7 px/pt 专用渲染检测印刷方框，于显示帧之后以 `boxesOnly` 帧返回，`ReadingModel` 按页保存（不随像素缓存淘汰，计入 CPU 统计）。`ShellState::checkBoxAt/toggleCheckBox` 命中检测结果，`AnnotationModel::toggleBoxMark` 以一条历史记录添加或移除框内的 ✓/✗ 笔迹（普通 InkStroke，存储与导出格式不变）；✓/✗ 由 `ShellState::crossMarks` 按页面文字或 OCR 语言决定。打字工具默认样式（颜色/加粗/倾斜）在 `AnnotationModel`，持久化在 `WorkspaceState`。详见 [CHECK_BOXES.md](CHECK_BOXES.md)。

2026-11-26 输入法跟随文档语言：`ShellState::documentLanguage` 由 `languagedetect.*` 对已到达的文字页（文字层或 OCR）累计判断，不足时依次用文件名和 OCR 语言；页面文字到达时增量计算，不额外请求 PDFium。`InputSourceSwitcher`（UI 线程）在应用位于前台且有文档时经 `InputSources`（macOS Text Input Sources / Windows 键盘布局）切换系统输入法，失去前台、关闭文档或退出时恢复。偏好保存在 `WorkspaceState`。详见 [INPUT_SOURCES.md](INPUT_SOURCES.md)。

2026-11-26 截图问 AI（用户明确要求，第一版范围之外的可选功能）：`AiHandoff`（UI 线程）用 `QQuickWindow::grabWindow()` 截取阅读器中框选的区域，经剪贴板和 `claude://` / `https://claude.ai/new?q=` / `https://chatgpt.com/?prompt=` 链接交给用户自己的 Claude 或 ChatGPT。目标切到前台后，经 `AiPlatform` 发送一次系统粘贴按键；不发送消息，不联网，不触及 PDFium 线程，也不改动标注和存储格式。详见 [ASK_AI.md](ASK_AI.md)。

2026-11-27 全书后台 OCR（用户明确要求）：`OcrBookQueue`（`src/ocr/ocrbookqueue.*`，UI 线程纯逻辑）记录每页状态（未知/原生/完成/进行中/失败）、离当前页最近（同距离先后页）的顺序、暂停和闲置判断；`ShellState::schedule` 只在所有前台请求（可见页、原生文字、前台 OCR、非可见页清晰化、页尺寸元数据）都没有时，并且距最近一次滚动/缩放/跳页/选文/编辑已满 `OcrBookConfig::idleMs`，才发出一页后台请求。这一页先在 PDFium 唯一线程上作为 `PdfRequest::ocrProbe` 处理：读取原生字符，有字就只记为原生页；没有字才在同一个任务里生成 OCR 底图。之后交给 OCR 线程识别，下一页要等这一页结束，因此任一时刻最多只有一张底图在途。前台 OCR 会通过 Tesseract 取消回调中止正在进行的后台页，并把它放回队列；PDFium 渲染不能中断，滚动时只丢弃它的结果，再把该页放回队列。结果由 `OcrBookStore`（只在 OCR 线程使用）写入 `ocr-books-v1/<PDF SHA-256>/<profile>/`，profile 散列包含格式版本、Tesseract 版本、语言、模型散列和识别管线。`OcrBookReader` 是线程无关的只读接口，供以后的全文搜索使用。存储与答案工作区分开，不写进 PDF，不进入导出。详见 [OCR_SELECTION.md](OCR_SELECTION.md)。
