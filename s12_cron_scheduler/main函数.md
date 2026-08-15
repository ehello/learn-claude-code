# main 函数与运行时线程模型

s12 跑起来后是 **1 个进程、3 个线程**（主线程 + 2 个 daemon 线程），由 `main()`（code.py:771）在启动时通过 `start_runtime_threads()`（:734）拉起。

## 线程分工

| 线程 | 入口 | 节拍 | 职责 |
|------|------|------|------|
| `主线程` | `main`（:771） | 阻塞在 `input()` | 读用户输入，顺带消费`cron_queue`定时任务，拿到后调 `run_agent_turn_locked` 跑 Agent。|
| `cron-scheduler生产者` | `cron_scheduler_loop`（:638） | 间隔 1 秒（`wait(1.0)`：每轮等 1 秒再干活，是固定间隔而非固定频率，周期含 `poll_due_jobs` 耗时会略漂移；cron 只有分钟粒度且 `last_fired` 按分钟去重，无需精确，30 秒轮询都够） | 调 `poll_due_jobs(now)`，把到点的 job 标记 `pending_delivery` 并放进 `cron_queue`——**只入队，不碰 LLM** |
| `cron-queue-processor消费者` | `queue_processor_loop`（:721） | 间隔 0.2 秒（`wait(0.2)`：每轮等 0.2 秒再检查。等的是「`cron_queue` 出现任务」「`agent_lock` 被释放」这类不可预测的时刻，且希望一发生就立刻投递，0.2 秒即投递延迟上界：到点任务、排队任务最多等 0.2 秒就能送进 Agent） | 检查 `cron_queue`，非空且能抢到 `agent_lock` 时调 `run_agent_turn_locked()` 把定时任务送进 Agent |

## 锁

锁互斥是保护共享资源的。
> `Lock` 与 `RLock` 的区别：是否允许同一个线程嵌套重复获取同一把锁。同一线程重复 acquire，前者死锁，后者允许（内部计数）。s12 里 `save_durable_jobs` 的调用点其实都已持锁，删掉它内部的 `with cron_lock` 把 `RLock` 换普通 `Lock` 也能跑——但那样正确性就从「代码保证」降级为「人记得住」：每个新调用点都得有人记得先持锁，没有任何机制帮你检查。

| 原语 | 类型 | 参与线程 | 保护的共享资源 | 作用 |
|------|------|----------|----------------|------|
| `agent_lock` | `threading.Lock` | `主线程`、`cron-queue-processor消费者` | `session_history`（全局对话历史） | 保证同一时刻只有一个 agent turn。若并发，两边同时追加消息会打乱 `tool_use`/`tool_result` 配对，两个 `agent_loop` 的回复互相污染 |
| `cron_lock` | `threading.RLock` <br> 如 `schedule_job` 持锁时（:436）调 `save_durable_jobs` 再次拿锁（:370） | `cron-scheduler生产者`、`cron-queue-processor消费者`、`主线程`（后两者跑 `agent_loop` 时经两类路径拿锁：harness 每轮固定执行的 `consume_cron_queue`/`acknowledge_cron_jobs`；模型主动调用的 `schedule_cron`/`list_crons`/`cancel_cron` 工具） | `scheduled_jobs`、`cron_queue` | 入队（`poll_due_jobs`）、消费（`consume_cron_queue`）、确认/回滚（`acknowledge`/`restore_cron_jobs`）、增删任务（`schedule_job`/`cancel_job`）互不交错。|
| `RUNTIME_STOP` | `threading.Event` | `cron-scheduler生产者`、`cron-queue-processor消费者` | —（退出信号） | 两线程都用 `stop_event.wait(间隔)` 作节拍器兼退出信号：平时相当于 sleep，`stop_runtime_threads()`（:758）set 后各自在下一拍立即退出，`join(timeout=1)` 收尾 |
| `runtime_threads` | `list[Thread]` | 调用 `start/stop_runtime_threads` 的线程（当前只有 `主线程`） | —（线程句柄列表） | 供 `stop_runtime_threads` 逐个 `join`。`start`/`stop` 只被 `main` 各调用一次，无需幂等保护；原有的 `runtime_lock` + `runtime_started` 守卫因无并发、无重复调用，教学版已删 |