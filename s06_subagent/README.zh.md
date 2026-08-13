# s06: Subagent — 给子任务一段独立上下文

[English](README.md) · [中文](README.zh.md) · [日本語](README.ja.md)

s01 → s02 → s03 → s04 → s05 → `s06` → [s07](../s07_skill_loading/) → s08 → ... → s16 → s17

> Subagent 从全新的 `messages[]` 开始。最终文本返回父循环，中间对话不会进入父上下文。
>
> **Harness 层**: 委派 — 在另一段对话上下文中处理一个明确的子任务。

---

## 问题

Agent 在修一个 bug。为了追踪调用链，它读取了许多文件；每次工具调用和结果都会留在父循环的 `messages[]` 中。调用链已经弄清以后，多数中间细节不再需要，却仍然占用上下文。

---

## 解决方案

![Subagent Overview](images/subagent-overview.svg)

调用 `task` 时，会同步运行一个使用全新 `messages[]` 的嵌套 Agent Loop。循环结束后，它的最终文本会成为父对话中的工具结果。

这里隔离的是消息，不是进程或文件系统。父 Agent 与子 Agent 共享 `WORKDIR`，写文件和命令仍会影响同一个工作区。子 Agent 拥有五个基础工具，但没有 `task`；它的工具调用与父 Agent 使用同一组权限和生命周期 Hooks。

---

## 工作原理

**run_subagent** 创建新的消息列表，运行嵌套循环，并返回最终文本：

```python
SUB_TOOLS = list(BASE_TOOLS)  # no task tool

def run_subagent(prompt: str) -> str:
    messages = [{"role": "user", "content": prompt}]

    for _ in range(30):
        response = client.messages.create(
            model=MODEL, system=SUB_SYSTEM,
            messages=messages, tools=SUB_TOOLS, max_tokens=8000,
        )
        messages.append({"role": "assistant", "content": response.content})
        if response.stop_reason != "tool_use":
            return extract_text(response.content) or "(no summary)"

        results = []
        for block in response.content:
            if block.type == "tool_use":
                output = execute_tool(block, SUB_HANDLERS)
                results.append({... "content": output})
        messages.append({"role": "user", "content": results})

    return "Subagent stopped after 30 turns without a final answer."
```

主 Agent 调用时，跟调其他工具一样：

```python
TASK_TOOL = {
    "name": "task",
    "description": "Run a subagent with fresh conversation context and return its final text.",
    "input_schema": {
        "type": "object",
        "properties": {"prompt": {"type": "string"}},
        "required": ["prompt"],
    },
}

TOOLS = [*BASE_TOOLS, TASK_TOOL]
TOOL_HANDLERS = {**BASE_HANDLERS, "task": run_subagent}
```

实际边界如下：

| 决策 | 选择 | 原因 |
|------|------|------|
| 对话 | 全新的 `messages[]` | 不把父对话复制给子 Agent |
| 执行 | 同一进程和 `WORKDIR` | 两个循环都能看到文件系统修改 |
| 返回值 | 只返回最终文本 | 子 Agent 的工具调用和结果不进入父消息列表 |
| 委派深度 | `SUB_TOOLS` 中没有 `task` | 本章只允许一层委派 |
| 工具策略 | 共享 Hooks | 父子循环使用相同的权限检查 |

父 Agent 与其他工具一样，通过 handler map 分发 `task`。子 Agent 使用 `SUB_SYSTEM`、`SUB_TOOLS` 和自己的局部 `messages` 列表。

---

## 试一下

```sh
cd learn-claude-code
python s06_subagent/code.py
```

试试这些 prompt：

1. `Use a subtask to find what testing framework this project uses`（子 Agent 去读文件，主 Agent 只收结论）
2. `Delegate: read all .py files in agents/ and summarize what each one does`
3. `Use a task to create s06_subagent/example/string_tools.py with a slugify(text: str) function, then verify it from the parent agent`

观察重点：是否出现 `[Subagent started]` / `[Subagent done]`？子 Agent 的工具调用是否以 `[sub] ...` 输出？父 Agent 是否只接收到 `task` 返回的最终文本？

答案：都为"是"

---

## 接下来

Agent 现在能拆任务了。但每个任务需要的知识不一样：改前端组件需要知道 React 规范，写 SQL 需要知道表结构。这些知识全塞进 system prompt，上下文直接爆了。

s07 Skill Loading → 技能按需注入，不在 system prompt 里堆文档。用到的时候才加载，和读文件一样自然。

<details>
<summary>深入 CC 源码</summary>

> 以下基于 CC 源码 `AgentTool.tsx`、`runAgent.ts`、`forkSubagent.ts`、`forkedAgent.ts` 的完整分析。

### 一、不是一种模式，是三种

教学版只讲了"全新的 messages[]"。CC 实际有三种执行模式：

| 模式 | 触发条件 | 上下文 |
|------|---------|--------|
| **Normal Subagent** | 指定了 `subagent_type`（normal path） | 全新 messages[]，只有 prompt |
| **Fork Subagent** | 没指定 `subagent_type`，fork gate 开启 | 通过 `buildForkedMessages()` 构造 cache-friendly 前缀，共享 prompt cache |
| **General-Purpose** | 没指定 `subagent_type`，fork gate 关闭 | 同 Normal |

### 二、Fork 模式：为了共享 Prompt Cache

这是教学版没有的核心概念。Fork 模式（`forkSubagent.ts:60-71`）不创建全新上下文，而是通过 `buildForkedMessages()`（`forkSubagent.ts:107-168`）构造 cache-friendly 消息前缀，保留父 assistant message 并生成 placeholder tool results。目的不是隔离，而是让 Anthropic API 的 prompt cache 命中：父子 Agent 的 system prompt、tools、messages 前缀完全一致，API 端不需要重算。

缓存命中的五个关键组件（`forkedAgent.ts:57-68`）：system prompt、tools、model、messages 前缀、thinking config，必须字节级一致。

### 三、Context Isolation 的精确粒度

先说清楚 `ToolUseContext` 是什么。

模型返回 `tool_use` 后，宿主要真的去执行这个工具。执行时，工具函数除了模型给的参数（`block.input`），还需要一堆**环境性的东西**：这次执行能不能被取消、输出往哪个界面写、哪些文件已经读过、这次调用属于哪条链路第几层。CC 把这些打包成一个对象，统一传给每个工具实现，这个对象就是 `ToolUseContext`——可以理解为「工具执行时的宿主运行时环境」。

于是问题来了：spawn 子 Agent 时，这份环境怎么给？教学版说"子 Agent 有全新的 messages[]，所以是隔离的"，但 messages[] 干净不等于环境也干净。"隔离"不是一个开关。

`createSubagentContext()`（`forkedAgent.ts:345-462`）就是在造这份环境。它不是简单地"复制父的"或"全部清空"，而是逐字段决定：哪些新建、哪些克隆、哪些共享。

下面表格里的字段，全都是**子 Agent 那个 `ToolUseContext` 对象的属性**——也就是 `createSubagentContext()` 返回值上的 key。父 Agent 有一个同类型的 context，子 Agent 也有一个；两者是两个不同的对象，差别就在这几个字段各自怎么来的。粗略地说：

```
父 Agent 的 ToolUseContext          子 Agent 的 ToolUseContext
+--------------------------+        +--------------------------+
| abortController          | -----> | abortController  新建(挂到父下面) |
| setAppState              |   X    | setAppState      no-op / 共享     |
| readFileState            | =copy=>| readFileState    克隆快照         |
| queryTracking            | -----> | queryTracking    新 chainId, depth+1 |
+--------------------------+        +--------------------------+
```

所以隔离是**按字段**发生的：

| `ToolUseContext` 字段 | 子 Agent 侧的行为 | 为什么这么设计 |
|------|------|---------------|
| `abortController` | 新建一个 child controller，父 abort 向下传播 | 子 Agent 要能被单独取消（超时/自己出错），但用户在父终端按 Ctrl-C 时，整棵子树必须一起停，不能留孤儿任务 |
| `setAppState` | 默认 no-op；sync agent 通过 `shareSetAppState` 共享（`runAgent.ts:697-714`） | 这是改动终端 UI 状态的入口。后台跑的子 Agent 若直接写 UI，输出会和父 Agent 的交互串在一起，所以默认丢弃；同步子 Agent 反正父 Agent 正阻塞等着，让它直接往同一个界面写反而更好 |
| `readFileState` | **从父克隆**（spawn 那一刻的快照，不是共享引用，之后双方的读取记录互不回写） | 记录"哪些文件读过、内容与 mtime"。克隆过来，子 Agent 不必把父刚读过的文件再读一遍（省 token），也能沿用"改文件前必须先读过"这条校验。代价是父 Agent 看不到子 Agent 后来读了什么——子 Agent 改完文件，父 Agent 往往要自己重读一次才能编辑 |
| `queryTracking` | 新的 chainId，`depth = parentDepth + 1` | 用于遥测与递归深度限制：新 chainId 让这条子链路的调用可被单独归因，depth+1 使嵌套层数可判断、能卡住无限套娃 |

结论：子 Agent 不是完全隔离的。真正干净隔离的只有 messages[]（对话历史），文件读取状态是从父继承的，取消信号是向下打通的。UI 和通知的隔离程度还取决于走哪条执行路径——sync / async / fork / teammate 四种各不相同。

### 四、递归 Fork 防护

教学版用"子 Agent 不给 task 工具"表达递归保护。真实实现更精细：`isInForkChild()`（`forkSubagent.ts:78-89`）检查对话历史中是否有 `FORK_BOILERPLATE_TAG`，有就拒绝。但 `constants/tools.ts:36-46` 中 `Agent` 工具默认在所有 agent 的禁用集合里，`USER_TYPE === 'ant'` 时例外；`forkSubagent.ts:73-89` 针对 fork child 有专门的递归保护；`agentToolUtils.ts:100-110` 在 teammate 场景下有特殊放行。不是简单的"禁止新的子 Agent"。

### 五、Permission Bubbling

Fork Agent 的 `permissionMode: 'bubble'`（`forkSubagent.ts:67`）意味着子 Agent 的权限弹窗冒泡到父终端，用户在主终端里审批子 Agent 的操作。

### 六、Async vs Sync

教学版只展示了同步子 Agent（父等着子跑完）。CC 还支持异步路径（`AgentTool.tsx:686-764`）：`run_in_background: true` 时异步启动，返回 `{ status: 'async_launched' }` 立即给父 Agent，子 Agent 完成后通过通知机制告知父 Agent。实际触发条件不止 `run_in_background`，还有 auto-background、assistant force async、coordinator/proactive 等路径。

### 教学版的简化是刻意的

- 三种模式 → 一种（fresh messages）：概念清晰
- Prompt cache 共享 → 省略：教学版不涉及 API 层优化
- 递归 fork 防护 → 简化为"子 Agent 无 task 工具"
- Async → 省略（留给 s11）：s06 先理解同步模型

</details>

<!-- translation-sync: zh@v2, en@v2, ja@v2 -->
