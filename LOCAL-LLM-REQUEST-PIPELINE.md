# 一次请求的完整旅程：从 HTTP JSON 到模型输入

> 以本仓库 [s01_agent_loop/code.py](s01_agent_loop/code.py) 对接本地 `llama-server`（Qwen3-0.6B-Q8_0）为例，拆解 `client.messages.create(...)` 这一行背后实际发生的十个阶段。
>
> 文中所有日志片段、prompt 文本、token id 均来自真实抓取，抓取方法见文末「如何自己复现」。

---

## 全景图

```
┌─ 客户端 (Python) ───────────────────────────────────────┐
│  ① code.py 构造 messages[]                              │
│  ② Anthropic SDK 序列化 → HTTP POST /v1/messages        │
└──────────────────────┬──────────────────────────────────┘
                       │  JSON over HTTP
┌─ llama-server ───────▼──────────────────────────────────┐
│  ③ 路由到 Anthropic 兼容层                              │
│  ④ 协议转换：Anthropic schema → 内部通用参数            │
│  ⑤ Jinja 模板渲染 → 一整个字符串   ★ 关键跃迁           │
│  ⑥ 生成输出解析器（反向推导模型的格式约定）             │
│  ⑦ Tokenize：字符串 → token id 序列                     │
│  ⑧ 分配 slot + KV 前缀缓存复用                          │
│  ⑨ Prefill → 逐 token 采样解码                          │
│  ⑩ 解析输出文本 → 结构化 tool_use → 转回 Anthropic 格式 │
└──────────────────────┬──────────────────────────────────┘
                       │  JSON over HTTP
┌─ 客户端 ─────────────▼──────────────────────────────────┐
│  stop_reason == "tool_use" → 执行 bash → 回灌结果       │
│  → 回到 ①，循环继续                                     │
└─────────────────────────────────────────────────────────┘
```

**整条链路的核心认知**：阶段 ⑤ 是一次**信息形态的坍缩**。在它之前，一切都是结构化的 JSON（角色、工具、schema、类型）；在它之后，只剩**一个扁平的字符串**。模型从来没有"看见"过你的 JSON——它只看见文本。理解这一点，Agent 开发中大半的困惑都会消解。

---

## ① 客户端构造 messages[]

`agent_loop` 里维护的就是一个不断增长的 Python list：

```python
messages = [
    {"role": "user", "content": "Use the bash tool to run: echo hi"},
]
```

工具定义和 system prompt 是**每轮都完整重发**的独立字段——服务端不存任何会话状态，所谓"对话记忆"完全靠客户端每次把全部历史再传一遍。这是理解后续 s08 上下文压缩、s09 记忆系统为什么必要的前提：历史只会变长，而窗口有限。

## ② SDK 序列化并发出 HTTP 请求

`Anthropic()` 客户端把参数拼成 JSON，POST 到 `{base_url}/v1/messages`。

想看到原始 body，用 SDK 自带的日志开关（服务端**不记录** HTTP body，这层只能在客户端看）：

```powershell
$env:ANTHROPIC_LOG="debug"; python s01_agent_loop/code.py
```

实测输出：

```
[anthropic._base_client:498 - DEBUG] Request options: {'method': 'post',
  'url': '/v1/messages', 'timeout': Timeout(connect=5.0, read=600, ...),
  'idempotency_key': 'stainless-python-retry-61a86f5a-...', 'json_data': {...}}
[anthropic._base_client:1074 - DEBUG] Sending HTTP Request: POST http://127.0.0.1:8080/v1/messages
[httpx:1025 - INFO] HTTP Request: POST http://127.0.0.1:8080/v1/messages "HTTP/1.1 200 OK"
```

`json_data` 即完整请求体。注意 `idempotency_key`——SDK 自动带了幂等键和重试逻辑，这是自己手撸 `requests` 容易漏掉的一层。

## ③ 路由到 Anthropic 兼容层

`llama-server` 同时暴露 OpenAI 风格的 `/v1/chat/completions` 和 **Anthropic 风格的 `/v1/messages`**。正因为后者存在，本仓库的代码一行都不用改就能指向本地模型。

实测该端点返回的是标准 Anthropic 结构：

```json
{"id":"chatcmpl-...","type":"message","role":"assistant",
 "content":[{"type":"tool_use","id":"3s7H5...","name":"bash","input":{"command":"ls -a"}}],
 "stop_reason":"tool_use","stop_sequence":null,
 "usage":{"cache_read_input_tokens":0,"input_tokens":174,"output_tokens":25}}
```

## ④ 协议转换：Anthropic → 内部通用参数

服务端把 Anthropic 特有的字段归一化成内部统一表示，几处关键映射（从渲染结果可反推出来）：

| Anthropic 请求字段 | 转换后 |
| --- | --- |
| 顶层 `system` 字符串 | 一条 `system` 角色消息 |
| `tools[].input_schema` | `tools[].function.parameters` |
| `content` 里的 `tool_use` 块 | assistant 消息的工具调用 |
| `content` 里的 `tool_result` 块 | 一条工具返回消息 |
| `max_tokens` | 采样上限 |

## ⑤ Jinja 模板渲染 —— 关键跃迁

`--jinja` 启用后，服务端用 GGUF 内嵌的 chat template 把结构化消息渲染成一个字符串。这是最值得亲眼看一次的东西。

用 `--log-prompts-dir` 落盘，s01 跑一轮 `echo hi` 得到的**第二轮** prompt（含工具结果回灌）完整长这样：

```
<|im_start|>system
You are a coding agent at C:\Users\10623\Desktop\learn-claude-code. Use bash to solve tasks. Act, don't explain.

# Tools

You may call one or more functions to assist with the user query.

You are provided with function signatures within <tools></tools> XML tags:
<tools>
{"type": "function", "function": {"name": "bash", "description": "Run a shell command.", "parameters": {"type": "object", "properties": {"command": {"type": "string"}}, "required": ["command"]}}}
</tools>

For each function call, return a json object with function name and arguments within <tool_call></tool_call> XML tags:
<tool_call>
{"name": <function-name>, "arguments": <args-json-object>}
</tool_call><|im_end|>
<|im_start|>user
Use the bash tool to run: echo hi<|im_end|>
<|im_start|>assistant
<think>
Okay, the user wants me to use the bash tool to run the command echo hi. ...
</think>

<tool_call>
{"name": "bash", "arguments": {"command": "echo hi"}}
</tool_call><|im_end|>
<|im_start|>user
<tool_response>
hi
</tool_response><|im_end|>
<|im_start|>assistant
```

这段文本一次性回答了四个常见疑问：

**1. 「工具调用」本质上是提示工程。** 你在 `TOOLS` 里写的 JSON Schema，最终只是被塞进 system prompt 的一段普通文字，外加一句"请按 `<tool_call>` 格式输出"。模型侧没有任何特殊机制，它只是在续写文本。所以工具描述写得好不好，直接等价于提示词写得好不好。

**2. tool_result 在协议层是 `user` 角色。** 看 `<|im_start|>user\n<tool_response>`。这解释了 [code.py](s01_agent_loop/code.py) 里为什么是：

```python
messages.append({"role": "user", "content": results})
```

工具结果不是什么第三种角色，它就是"用户"把执行结果告诉模型。

**3. 上一轮的 `<think>` 被完整拼回了历史。** 思考内容会持续占用后续每一轮的上下文预算。对 0.6B 这种小模型尤其致命——裸测时 64 token 全被 think 吃掉，一个字正文都没输出，`stop_reason` 直接是 `max_tokens`。

**4. 末尾的 `<|im_start|>assistant\n` 是"起跑线"。** 模型的工作就是从这里往下续写。整个 LLM 应用的复杂性，最后都收敛成"如何构造这个字符串"。

> 想快速迭代 prompt 而不真跑推理，用 `/apply-template` 端点，POST 消息体直接返回渲染结果。

## ⑥ 生成输出解析器

渲染是「结构 → 文本」，那反向的「文本 → 结构」怎么做？服务端在启动时做一次**差分分析**：拿模板分别渲染带/不带工具调用的样例，对比差异，反推出该模型的格式约定。`-lv 5` 下可见：

```
--- Tool Call Structure ---
tool_mode: JSON_NATIVE          supports_tools: true
per_call_start: '<tool_call>\n'  per_call_end: '</tool_call>'
name_field: 'name'               args_field: 'arguments'
supports_parallel_calls: true
reasoning_mode: TAG_BASED
reasoning_start: '<think>\n'     reasoning_end: '\n</think>\n'
```

调试「模型明明输出了工具调用却没被识别成 `tool_use`」时，看这里。

> ⚠️ 实测在 Qwen3 上此阶段有一处告警：
> ```
> Error: Callee is not a function: got Undefined (hint: 'lstrip')
> ```
> Qwen3 的模板用了 Jinja 的 `lstrip`，而 llama.cpp 内置的 minja 引擎未实现它，导致 reasoning 分析阶段回退。目前不影响工具调用，但若日后遇到 thinking 解析异常，根因在此。

## ⑦ Tokenize

字符串被切成整数序列。`<|im_start|>` 这类标记是**单个特殊 token**，不是逐字符编码。用 `/tokenize` 端点实测 `<|im_start|>user\nhi<|im_end|>\n`：

```
151644  872  198  6023  151645  198
   ↑     ↑    ↑     ↑      ↑      ↑
im_start user  \n   hi   im_end   \n
```

模型真正的输入就是这串数字。`usage.input_tokens` 数的也是它。

## ⑧ 分配 slot 与 KV 前缀缓存复用

服务端预置多个并发 slot（本次配置 `n_slots = 4`，各 `n_ctx = 40960`）。请求进来时挑一个空闲 slot，并**尽可能复用上一轮已算好的 KV cache**。

这是 agent loop 性能的关键。日志显示第二、三轮的复用情况：

```
slot operator(): id 3 | task 232 | cached n_tokens = 175, memory_seq_rm [175, end)
slot operator(): id 3 | task 345 | cached n_tokens = 297, memory_seq_rm [297, end)
```

含义是：前 175（297）个 token 与上轮完全相同，直接复用缓存，只需重算之后新增的部分。

**这解释了 agent loop 为什么可行**：每轮虽然重发全部历史，但由于历史是「只在尾部追加」的，前缀永远命中缓存，代价只与新增内容成正比，而非与总长度成正比。

> 反过来说，**任何改动历史开头的操作都会作废整个缓存**。这就是为什么 s08 的上下文压缩要谨慎设计切分点，也是为什么 system prompt 里塞动态内容（如时间戳）是性能反模式。

## ⑨ Prefill 与解码

prompt token 批量前向计算（prefill），然后进入逐 token 采样循环，每步产出一个 token 并追加。日志可见采样链与吞吐：

```
sampler chain: logits -> penalties -> dry -> top-n-sigma -> top-k -> typical -> top-p -> min-p -> ...
eval time = 75.38 ms / 10 tokens (7.54 ms per token, 132.66 tokens per second)
```

直到遇到 `<|im_end|>`、达到 `max_tokens`，或命中 stop 条件才停。

## ⑩ 解析输出并转回 Anthropic 格式

模型吐出的仍然是纯文本，例如：

```
<tool_call>
{"name": "bash", "arguments": {"command": "echo hi"}}
</tool_call>
```

阶段 ⑥ 生成的解析器把它切出来，转成结构化的 `{"type":"tool_use","name":"bash","input":{...}}`，补上一个随机 `id`，并把 `stop_reason` 设为 `"tool_use"`。再包装成 Anthropic 响应格式返回。

## 闭环：回到客户端

`code.py` 收到响应后：

```python
if response.stop_reason != "tool_use":
    return                          # 模型不再要工具，本轮结束
...
output = run_bash(block.input["command"])
results.append({"type": "tool_result", "tool_use_id": block.id, "content": output})
messages.append({"role": "user", "content": results})   # 回灌，回到 ①
```

`tool_use_id` 必须与请求里的 `id` 对应——这是模型分辨「哪个结果属于哪次调用」的唯一依据，并行调用多个工具时尤其重要。

---

## 一张对照表：同一份信息在各阶段的形态

| 阶段 | `bash` 工具的存在形式 |
| --- | --- |
| ① 客户端 | Python dict，带 `input_schema` |
| ② HTTP | JSON 对象 |
| ④ 内部表示 | 归一化的 function 定义 |
| ⑤ 渲染后 | **system prompt 里的一段纯文本** |
| ⑦ token | 若干整数 |
| ⑨ 模型输出 | 文本 `<tool_call>{...}</tool_call>` |
| ⑩ 响应 | 结构化 `tool_use` 块 |

结构化 → 文本 → 结构化。中间那段"文本"就是 LLM 能力的边界所在，也是所有 Agent 工程发力的地方。

---

## 如何自己复现

启动带调试的服务：

```powershell
llama-server -m "C:\Soft\llama\model\Qwen3-0.6B-Q8_0.gguf" --port 8080 --jinja `
  --log-prompts-dir .\llama-prompts `   # 阶段⑤：每次请求落一个 txt
  --log-file .\llama-server.log `       # 阶段⑥⑧⑨：内部日志
  -lv 5                                 # 提高 verbosity
```

对应的 `.env`（`ANTHROPIC_API_KEY` 必须非空，llama-server 不校验但 SDK 构造时要求）：

```
ANTHROPIC_API_KEY=sk-local
ANTHROPIC_BASE_URL=http://127.0.0.1:8080
MODEL_ID=Qwen3-0.6B-Q8_0
```

各阶段观察手段速查：

| 想看 | 手段 |
| --- | --- |
| 原始 HTTP body（②） | 客户端 `$env:ANTHROPIC_LOG="debug"` |
| 渲染后的最终 prompt（⑤） | `--log-prompts-dir`，或 `POST /apply-template` |
| 模板解析规则（⑥） | `-lv 5` 日志中的 `Tool Call Structure` |
| token 序列（⑦） | `POST /tokenize` |
| 缓存复用与吞吐（⑧⑨） | 日志中 `cached n_tokens` / `print_timing` |

> 注意：`-lv 5` 日志增长很快（跑几轮即 0.6 MB），长期运行建议降回默认或 `--log-disable`。
> `/slots` 端点在实测的这个 build 上只返回 `id / n_ctx / speculative / is_processing`，看不到 prompt 内容。

---

## 小模型实测注意

用 Qwen3-0.6B 验证流程完全够（离线、免费、循环逻辑清晰），但它的指令遵循能力有限：

- **不稳定地调用工具**：中文提示「创建一个文件…」时它只回了段文本没调 bash；改成英文明确说 "Use the bash tool to run: ..." 才正常。s01 只有一个工具都这样，到多工具章节会更明显。
- **假设自己在 Linux**：生成 `ls -a`、`echo hi > f.txt` 等命令。在 PowerShell 下部分恰好能跑，但 `grep`、`cat` 迟早失败——这是 `SYSTEM` 提示词没声明操作系统导致的。

跑 s09 之后的记忆 / 任务图 / 多 Agent 章节，建议换 7B 以上带 tool-calling 训练的 GGUF，只需改 `-m` 参数，`.env` 不用动。
