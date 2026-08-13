---
name: code-review
description: 执行彻底的代码审查，涵盖安全、性能和可维护性分析。当用户要求审查代码、检查 bug 或审计代码库时使用。
---

# Code Review Skill（代码审查技能）

你现在具备进行全面代码审查的能力。遵循以下结构化方法：

## 审查清单

### 1. 安全（关键）

检查项：
- [ ] **注入漏洞**：SQL、命令、XSS、模板注入
- [ ] **认证问题**：硬编码凭据、弱认证
- [ ] **授权缺陷**：缺失访问控制、IDOR（越权访问对象）
- [ ] **数据暴露**：日志、错误信息中泄露敏感数据
- [ ] **加密**：弱算法、密钥管理不当
- [ ] **依赖**：已知漏洞（用 `npm audit`、`pip-audit` 检查）

```bash
# 快速安全扫描
npm audit                    # Node.js
pip-audit                    # Python
cargo audit                  # Rust
grep -r "password\|secret\|api_key" --include="*.py" --include="*.js"
```

### 2. 正确性

检查项：
- [ ] **逻辑错误**：差一错误、空值处理、边界情况
- [ ] **竞态条件**：无同步的并发访问
- [ ] **资源泄漏**：未关闭的文件、连接、内存
- [ ] **错误处理**：被吞掉的异常、缺失的错误路径
- [ ] **类型安全**：隐式转换、any 类型

### 3. 性能

检查项：
- [ ] **N+1 查询**：循环里的数据库调用
- [ ] **内存问题**：大对象分配、引用滞留
- [ ] **阻塞操作**：异步代码中的同步 I/O
- [ ] **低效算法**：能 O(n) 却写成 O(n^2)
- [ ] **缺失缓存**：重复的昂贵计算

### 4. 可维护性

检查项：
- [ ] **命名**：清晰、一致、有描述性
- [ ] **复杂度**：函数超过 50 行、嵌套超过 3 层
- [ ] **重复**：复制粘贴的代码块
- [ ] **死代码**：未使用的导入、不可达分支
- [ ] **注释**：过时、冗余，或该有却没有

### 5. 测试

检查项：
- [ ] **覆盖率**：关键路径已测试
- [ ] **边界情况**：空值、空集合、边界值
- [ ] **Mock**：外部依赖已隔离
- [ ] **断言**：有意义、具体的检查

## 审查输出格式

```markdown
## 代码审查：[文件/组件名]

### 摘要
[1-2 句概述]

### 严重问题
1. **[问题]**（第 X 行）：[描述]
   - 影响：[可能出什么问题]
   - 修复：[建议方案]

### 改进建议
1. **[建议]**（第 X 行）：[描述]

### 做得好的地方
- [值得肯定的部分]

### 结论
[ ] 可以合并
[ ] 需要小幅修改
[ ] 需要大幅修改
```

## 需要重点标记的常见模式

### Python
```python
# 差：SQL 注入
cursor.execute(f"SELECT * FROM users WHERE id = {user_id}")
# 好：
cursor.execute("SELECT * FROM users WHERE id = ?", (user_id,))

# 差：命令注入
os.system(f"ls {user_input}")
# 好：
subprocess.run(["ls", user_input], check=True)

# 差：可变默认参数
def append(item, lst=[]):  # Bug：共享的可变默认值
# 好：
def append(item, lst=None):
    lst = lst or []
```

### JavaScript/TypeScript
```javascript
// 差：原型污染
Object.assign(target, userInput)
// 好：
Object.assign(target, sanitize(userInput))

// 差：使用 eval
eval(userCode)
// 好：永远不要对用户输入使用 eval

// 差：回调地狱
getData(x => process(x, y => save(y, z => done(z))))
// 好：
const data = await getData();
const processed = await process(data);
await save(processed);
```

## 审查常用命令

```bash
# 查看近期变更
git diff HEAD~5 --stat
git log --oneline -10

# 查找潜在问题
grep -rn "TODO\|FIXME\|HACK\|XXX" .
grep -rn "password\|secret\|token" . --include="*.py"

# 检查复杂度（Python）
pip install radon && radon cc . -a

# 检查依赖
npm outdated  # Node
pip list --outdated  # Python
```

## 审查流程

1. **理解背景**：阅读 PR 描述、关联 issue
2. **运行代码**：尽可能本地构建、测试、运行
3. **自上而下阅读**：从主入口开始
4. **检查测试**：变更是否有测试？测试是否通过？
5. **安全扫描**：运行自动化工具
6. **人工审查**：使用上面的清单
7. **撰写反馈**：具体、给出修复建议、态度友善
