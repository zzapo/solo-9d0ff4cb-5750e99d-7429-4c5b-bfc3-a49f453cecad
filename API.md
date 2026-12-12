# 扫相 API 说明（rc-phase-scan）

服务是一个零第三方依赖的 C++17 原生进程（`rcserve`），核心求解库为
`librcsolver`（C ABI，可被台架直接链接）。Docker Compose 启动后监听
`0.0.0.0:8080`（可用 `RC_PORT` / `PORT` / `--port` 或 Compose 的
`RC_HOST_PORT` 覆盖）。

- 输入位串 `bits`：长度 1～65536，仅含字符 `0`/`1`（也接受 `[1,0,...]`
  数组形式）。
- 位宽 `T`：数值 `0.5` 或 `0.6`（也接受字符串 `"0.5"`/`"0.6"`）。
- 档位 `k`：1～64，采样偏移 `δ = k·T/64`。不传 `k` 时一次返回全部 64 档。

## 端点

| 方法 | 路径 | 说明 |
| --- | --- | --- |
| GET | `/` | 服务与接口自描述 |
| GET | `/healthz` | 存活检查、请求计数、RSS（`vmhwm_kb` 为 `/proc` 权威高水位） |
| GET | `/selftest` | 运行三条公布锚点并返回逐项结果 |
| POST | `/scan` | 全 64 档扫描；body 可含可选 `k` 只取一档 |
| GET | `/scan?bits=...&T=0.5[&k=40]` | 同上的查询参数形式 |
| POST | `/phase` | 单档扫描，body 必须含 `k` |
| GET | `/phase?bits=...&T=0.5&k=40` | 单档查询形式 |
| POST | `/batch` | 批量：`{"requests":[ {…}, {…} ]}` |
| OPTIONS | 任意上述路径 | CORS 预检（204） |

路径前缀别名：`/api`、`/api/v1`、`/v1`、`/rc`；端点别名 `sweep`、`solve`
（例如 `POST /api/v1/solve`）。`POST /` 等价于 `POST /scan`。

请求字段名兼容：`bits` / `bitstring` / `bit_string` / `bitstream` /
`data` / `stream` / `word` / `pattern`；`T` / `t` / `bit_width` /
`bitwidth` / `width` / `period`；`k` / `phase` / `gear` / `phase_k`。

## 全扫响应（`POST /scan`）

```json
{
  "ok": true,
  "service": "rc-phase-scan",
  "version": "1.0.0",
  "bits": "101011",
  "n": 6,
  "T": 0.5,
  "phase_count": 64,
  "phases": [
    {
      "k": 40,
      "sample_offset": 0.3125,
      "last_voltage": 0.8669045608923144,
      "first_error": null,
      "correct": true,
      "cascade_length": 5,
      "cascade_start": 1,
      "cascade": { "length": 5, "start": 1 }
    }
  ]
}
```

每个 phase 对象的规范字段：

| 字段 | 含义 |
| --- | --- |
| `k` | 档位 1～64 |
| `T` / `bit_width` | 位宽 |
| `sample_offset` / `sample_time` | 该位开始后的采样时刻 `kT/64`（秒） |
| `last_voltage` | **末位采样远端电压（V）**，双精度全值；与参考解误差远小于 1 µV |
| `first_error` | 首个误判位置（1 起）；全对为 `null`（另有别名 `first_error_position`、`error_position`，0 基别名 `first_error_index`） |
| `correct` | 是否整串判决全对（别名 `all_correct`、`ok`） |
| `cascade_length` | 全对时：任选一位翻转一次判决后，从该位起最多连续错几位（只计到串尾）；非全对为 `null` |
| `cascade_start` | 达到最大值的**最早起点**（1 起）；非全对为 `null` |
| `cascade` | `{length, start, max_consecutive_errors, run_length, start_position, earliest_start}` 嵌套对象；非全对为 `null` |

单档请求（`k` 给定或 `/phase`）除 `phases[0]` 外，还在顶层平铺
`k`、`last_voltage`、`first_error`、`correct`、`cascade_length`、
`cascade_start` 以及嵌套 `phase` 对象，方便不同取值习惯的客户端。

错误响应统一为 HTTP 4xx +：

```json
{ "ok": false, "error": { "code": "invalid_T", "message": "T must be 0.5 or 0.6" } }
```

错误码：`invalid_json`、`bad_request`、`invalid_bits`、`bits_too_long`、
`invalid_T`、`invalid_k`、`payload_too_large`(413)、`not_found`(404)、
`method_not_allowed`(405)。

## curl 示例

```bash
# 三条公布锚点
curl -s localhost:8080/selftest

curl -s -X POST localhost:8080/scan \
  -H 'Content-Type: application/json' \
  -d '{"bits":"101011","T":0.5}' | python3 -m json.tool | \
  grep -A8 '"k": 32'

curl -s 'localhost:8080/scan?bits=101011&T=0.5&k=40'

curl -s -X POST localhost:8080/phase \
  -H 'Content-Type: application/json' \
  -d '{"bits":"101011","T":0.5,"k":56}'

# 65536 位
python3 - <<'PY' >/tmp/big.json
import json
print(json.dumps({"bits": "10"*32768, "T": 0.5}))
PY
curl -s -X POST localhost:8080/scan -H 'Content-Type: application/json' --data @/tmp/big.json
```

## 命令行

```bash
make                       # 构建 build/rcscan、build/rcserve、librcsolver.{a,so}
./build/rcscan scan 101011 0.5              # 全 64 档 JSON
./build/rcscan scan 101011 0.5 --k 40 --pretty
./build/rcscan selftest                    # 锚点 + RSS
./build/rcscan stress --n 65536           # 最坏负载 + 16 MiB RSS 判定
make test                                  # 构建 + 差分测试 + HTTP 端到端
```

## 直接链接 C++/C 求解库

公开头文件 `include/rcsolver/rcsolver.h` 提供 C ABI：

```c
rc_phase_result_t out[RC_PHASE_COUNT];
int rc = rc_scan_all("101011", 6, 0.5, out);   /* 64 档 */
rc_phase_result_t p;
rc_scan_phase("101011", 6, 0.5, 40, &p);       /* 单档 */
```

```bash
make install PREFIX=/usr/local
gcc -O2 -std=c11 -I/usr/local/include examples/link_example.c \
    -L/usr/local/lib -lrcsolver -lm -lpthread -o link_example
```

Python 台架也可经 ctypes 调用 `librcsolver.so`（结构体布局见头文件），
或直接使用 HTTP 服务 / `examples/client.py`。
