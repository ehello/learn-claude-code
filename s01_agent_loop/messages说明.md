## 一轮对话

```json
`system` + `tools`

agent_loop
    { "role": "user", "content": [
        { "type": "text", "text": "..." }
    ] }  // content 也可直接用字符串 "..."


    { "role": "assistant", "content": [
        { "type": "thinking", "thinking": "..." },  // 仅在开启 extended thinking 时存在
        { "type": "text", "text": "..." },          // 模型可能输出也可能不输出，调用工具前给用户的进度提示
        { "type": "tool_use", "id": "tool_use_xxx1", "name": "...", "input": { } },
        { "type": "tool_use", "id": "tool_use_xxx2", "name": "...", "input": { } }
    ] }

    { "role": "user", "content": [ //role 仍是 "user"（对应 OpenAI API 里的 "tool" 角色）
        { "type": "tool_result", "tool_use_id": "tool_use_xxx1", "content": "..." },
        { "type": "tool_result", "tool_use_id": "tool_use_xxx2", "content": "..." }
    ] }


    { "role": "assistant", "content": [
        { "type": "thinking", "thinking": "..." },  // 仅在开启 extended thinking 时存在
        { "type": "text", "text": "..." }
    ] }  // content 也可直接用字符串 "..."；本轮 stop_reason = "end_turn"

agent_loop
    ...
```
