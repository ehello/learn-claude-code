# CronJob 字段说明

`CronJob`（code.py:263-271）是 s12 定时任务的核心数据结构，每个字段对应任务生命周期的一个维度。

| 字段 | 类型 | 默认值 | 示例 | 含义 | 相关代码 |
|------|------|--------|------|------|----------|
| `id` | `str` | 无（创建时生成） | `cron_a3f81c2e` | 任务唯一标识，格式 `cron_<8位十六进制>`，由 `new_cron_id()` 生成并保证不与现有任务冲突。取消任务（`cancel_job`）时按 id 查找 | `new_cron_id`（:420） |
| `cron` | `str` | 无（必填） | `*/5 * * * *`（每 5 分钟）、`30 9 * * 1-5`（工作日 9:30） | 5 字段 cron 表达式 `分 时 日 月 周`，决定**何时触发**。支持 `*`、`*/n`、`a,b`、`a-b`。创建时经 `validate_cron` 校验 | `cron_matches`（:293）、`validate_cron`（:350） |
| `prompt` | `str` | 无（必填，非空） | `"检查 tests/ 是否全部通过并汇总失败原因"` | 触发后交给 Agent 的任务内容。到点时以 `[Scheduled] {prompt}` 作为 user 消息注入对话 | `agent_loop`（:648） |
| `recurring` | `bool` | `True` | `False` → 下次到点触发一次后自动删除 | 触发一次还是循环触发。<br>`True`：每次表达式匹配都触发，投递确认后任务保留；<br>`False`：一次性任务，成功投递给模型并确认后自动从 `scheduled_jobs` 删除 | `acknowledge_cron_jobs`（:521-525） |
| `durable` | `bool` | `True` | `False` → 进程退出任务即消失 | 是否跨进程重启存活。<br>`True`：增删改即持久化到磁盘（`save_durable_jobs`），启动时 `load_durable_jobs` 恢复；<br>`False`：仅存内存，进程退出即消失 | `save_durable_jobs`（:369）、`load_durable_jobs`（:386） |
| `pending_delivery` | `bool` | `False` | `True` → 已到期入队、等模型接收 | 投递状态标记：任务已到期入队、但模型还没成功接收。它保证**至少一次投递**——API 调用失败时 `restore_cron_jobs` 依据它把任务放回队列，成功响应后 `acknowledge_cron_jobs` 清除 | `_enqueue_due_job`（:475）、`restore_cron_jobs`（:542） |
| `last_fired` | `str \| None` | `None` | `2026-08-14T09:30` | 最近一次触发的分钟标记。调度线程每 2 秒轮询一次，同一分钟会匹配多次，此字段防止同一分钟重复入队 | `poll_due_jobs`（:491） |

## 两个易混维度

`recurring` 与 `durable` 正交，控制的是不同的生命周期：

- `recurring`：**逻辑生命周期** —— 触发几次后任务消亡；
- `durable`：**存储生命周期** —— 进程重启后任务是否还在。

四种组合都合法：

| recurring | durable | 场景示例 |
|-----------|---------|----------|
| `True` | `True` | 每天 9 点检查 CI 状态（长期监控） |
| `True` | `False` | 本次会话内每 5 分钟轮询构建结果 |
| `False` | `True` | 明早 9 点提醒一次（今晚关机也不能丢） |
| `False` | `False` | 10 分钟后跑一次测试（会话内一次性延时） |

对应 CC `CronCreate` 工具的同名参数：`recurring`（"fire once at the next match, then auto-delete" vs 循环触发）和 `durable`（"persist to disk and survive restarts" vs "in-memory only"）。
