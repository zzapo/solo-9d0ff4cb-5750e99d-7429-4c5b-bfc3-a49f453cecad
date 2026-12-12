# 扫相 API · 均匀 RC 线相位扫描求解服务

面向“几档相位读数 + 自适应门限判决 + 单判决翻转级联”问题的完整交付：

- **C++17 求解库** `librcsolver`（稳定 C ABI，零第三方依赖，台架可直接链接）；
- **命令行工具** `rcscan`（扫描 / 锚点自检 / 65536 位压力与 RSS 判定）；
- **HTTP 服务** `rcserve`（原生 socket 实现，`Docker Compose` 一键启动）；
- Python 参考实现 + 987 项 C++/Python 差分比对 + 24 项 HTTP 端到端检查。

发布二进制为全静态链接；65536 位 × 64 档全扫约 **0.24 s**，服务进程
`/proc` 权威峰值 RSS（VmHWM）约 **2 MiB**（要求 ≤ 16 MiB）。

## 1. 问题与模型

- 均匀分布 RC 线：长度 `L = 1`，电压扩散系数 `D = 1`；初始电压为 0。
- 近端 `x = 0` 逐位保持 `0 V`/`1 V`，每位时长 `T ∈ {0.5, 0.6}`；
  远端 `x = 1` 开路（`u_x(1,t) = 0`）。
- 方程：`u_t = u_xx`，`u(x,0)=0`，`u(0,t)=b_j`（第 j 位保持 T），
  `u_x(1,t)=0`。
- 第 `k` 档（1～64）在每位开始后 `δ_k = kT/64` 采样远端电压。
- 门限由上一位**实际判决**决定：上一判 0（含首位）用 `0.35 V`，
  上一判 1 用 `0.65 V`；`v ≥ 门限` 判 1，否则判 0。
- 每档报告末位采样电压（误差 ≤ 1 µV）；读错报首错位置（1 起）。
- 全对时，任取一位把判决翻转一次，从该位起最多连续错几位（只计到串尾）；
  返回最大位数与**最早起点**。

### 解析解

远端单位阶跃响应（混合边界特征函数 `sin((n+1/2)πx)`）：

```
g(t) = 1 − (4/π) Σ_{n≥0} (−1)^n/(2n+1)
                  · exp(−(2n+1)² π² t / 4)
```

固定档位偏移 `δ` 时，第 j 位采样值是输入位的因果凸卷积：

```
v_j = Σ_{r=0}^{min(M,j−1)} b_{j−r} · w_r
w_0 = g(δ)
w_r = g(rT + δ) − g((r−1)T + δ),  r ≥ 1
```

权重非负且求和为 1；最慢模态按 `exp(−π²T r/4)` 衰减。取 `M = 48` 时
截断尾部小于 `1e-25`（T=0.5），特征级数取 160 项并在 `|term|<1e-18`
时提前终止，双精度结果与高精度参考在 `1e-12` 内一致。

### 级联指标的 O(N) 归约

全对时正常判决序列就是真位 `b`。定义 `p_j`（j≥2，0 基下标 j≥1）：
若第 j−1 位判决被翻成 `1−b_{j−1}`，第 j 位在对应门限下是否仍判错。
扰动链一旦出错，前一判决唯一为 `1−b_{j−1}`，故 `p_j` 是与翻转起点无关的
固定标记；翻转起点 s 的连错长度恰为 `1 + 从 s+1 起连续 p=1 的长度`。
因此最大值 = `1 + p` 数组最长连续 1 段长度，最早起点 = 最早最长段的起始
下标（`p` 全 0 时为 1）。单趟扫描同时完成电压卷积、正常判决、首错与级联
统计，无需 O(N²) 重放；该归约已用修正后的 O(N²) 暴力预言机在 538 个
全对随机用例上零差异验证。

## 2. 公布锚点（本机实测）

| 用例 | 期望 | 本实现 |
| --- | --- | --- |
| `T=0.5, bits=101011, k=32` | 首位错（首错位置 1） | 判决 `010101`，`first_error=1`（首采样 0.314554 V < 0.35） |
| `T=0.5, bits=101011, k=40` | 末位 ≈ `0.86690456 V` | `last_voltage = 0.8669045608923144` |
| 同上，翻转首位 | 连错 5 位，最早起点 1 | `cascade_length=5, cascade_start=1`（位置 1..5 错、第 6 位恢复） |
| `T=0.5, bits=101011, k=56` | 最多错 1 位 | `cascade_length=1, cascade_start=1` |

`./build/rcscan selftest` 与 `GET /selftest` 会自动校验这 5 项断言。

## 3. 目录结构

```
workspace/
├── Makefile                  # make all / test / rss / install / docker-build
├── Dockerfile                # gcc:12-bookworm 静态构建 → debian:12-slim 运行
├── docker-compose.yml        # rc-phase-scan 服务，宿主 8080 → 容器 8080
├── API.md                    # 完整 HTTP/CLI/C API 契约与字段别名
├── include/rcsolver/rcsolver.h   # 稳定 C ABI（rc_scan_all / rc_scan_phase / ...）
├── src/
│   ├── rcsolver.cpp          # 物理核：g(t)、权重卷积、判决、O(N) 级联、锚点
│   ├── rcapi.h               # 请求提取 + JSON 序列化（CLI 与服务共用）
│   ├── minijson.h            # 零依赖 JSON 解析/转义
│   ├── rcscan_cli.cpp        # rcscan 命令行
│   └── rcserve.cpp           # 零依赖 HTTP/1.1 服务（线程/连接）
├── tests/
│   ├── reference_rc.py       # 独立 Python 解析参考（可执行规格）
│   ├── diff_check.py         # 987 项 C++↔Python 比对 + 最大长度 + RSS
│   ├── http_check.py         # 启动服务的 24 项端到端检查
│   └── run_tests.sh          # 一键全部验证
└── examples/
    ├── link_example.c        # 链接 librcsolver 的 C 台架示例
    └── client.py             # HTTP 客户端示例（stdlib）
```

## 4. 快速开始

### 本地构建与测试（需要 g++/make，无第三方依赖）

```bash
make test          # 构建静态发布二进制并运行全部验证
# 或分步：
make all STATIC=1
./build/rcscan selftest
bash tests/run_tests.sh
```

命令行：

```bash
./build/rcscan scan 101011 0.5                # 全 64 档 JSON
./build/rcscan scan 101011 0.5 --k 40        # 单档
./build/rcscan scan 101011 0.5 --k 40 --pretty
./build/rcscan stress --n 65536              # 最坏负载 + RSS 判定（≤16384 KiB）
```

### Docker Compose 启动服务

```bash
docker compose up --build
# 或后台：docker compose up -d --build
curl -s localhost:8080/healthz
curl -s -X POST localhost:8080/scan \
  -H 'Content-Type: application/json' \
  -d '{"bits":"101011","T":0.5}'
curl -s localhost:8080/selftest
```

自定义宿主端口：`RC_HOST_PORT=9090 docker compose up --build`。

### 台架链接 C++ 求解库

```bash
make install PREFIX=/usr/local
gcc -O2 -std=c11 -I/usr/local/include examples/link_example.c \
    -L/usr/local/lib -lrcsolver -lm -lpthread -o link_example
./link_example
```

库同时产出 `build/librcsolver.a`（静态）与 `build/librcsolver.so`（C 导出
符号 `rc_scan_all`、`rc_scan_phase`、`rc_run_anchors`、`rc_version`、
`rc_peak_rss_kb`、`rc_proc_vmhwm_kb`）。HTTP 契约详见 **[API.md](API.md)**。

## 5. 精度、性能与内存（本机实测）

| 项目 | 结果 |
| --- | --- |
| 锚点 k=40 末位电压 | `0.8669045608923144`，与公布值差 < 1e-9 V（容差 1 µV） |
| C++ vs Python 解析参考 | 987 个相位比较（锚点、边界长度 1/2/…/1000、随机串、T=0.5/0.6、17 个代表档、5 条全扫 ×64 档、65536 位单档）全部一致，电压差 < 1e-9 |
| 65536 位 × 64 档耗时 | 约 0.24 s（静态 `-O2`，16 核机器；单核量级同阶） |
| 服务峰值 RSS（`/proc VmHWM`，最大请求后） | 1952 KiB（静态 `rcserve`） |
| `rcscan stress` 峰值 RSS（`/proc VmHWM`） | 约 0.9～1.6 MiB |
| 镜像内自检 | Docker 构建阶段执行 `rcscan selftest`，锚点失败则构建失败 |

> 备注：在本 Agent 沙箱内，Python 子进程谱系中的 `getrusage(RUSAGE_SELF)`
> 曾返回明显偏大的 `ru_maxrss`（与 `/proc/self/status` 的 `VmHWM` 不符，
> 属沙箱记账假象）；库因此额外提供 `rc_proc_vmhwm_kb()` 直接读
> `/proc/self/status`，测试与 `/healthz` 均以该权威值为准。标准 Docker
> 环境下两者一致。

## 6. 设计要点与边界处理

- 采样时刻 `k=64` 恰好落在位边界 `jT`：远端电压在热方程下连续，按第 j 位
  区间末端采样处理，公式自然覆盖。
- 门限比较严格按“达到门限即 1”实现为 `v >= θ`；数值误差 ~1e-12，远小于
  1 µV 报告容差与常规判决间隔。
- 即使某档中途出现误判，正常判决链仍按“上一位实际判决”继续推进
  （首错只记录第一个）；级联指标仅在整档全对时计算并返回。
- 输入校验：长度 1～65536、字符白名单、T 仅 0.5/0.6、k 仅 1～64；
  请求体上限 1 MiB；HTTP 服务设置收发超时与 CORS，每连接一线程，
  求解核无共享可变状态，可并发处理请求。
