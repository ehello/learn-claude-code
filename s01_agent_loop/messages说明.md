## 一轮对话

```json
`system` + `tools`

agent_loop
    { "role": "user", "content": [
        { "type": "text", "text": "..." }
    ] }  // content 也可直接用字符串 "..."


    { "role": "assistant", "content": [
        { "type": "thinking", "thinking": "..." },
        { "type": "tool_use", "id": "tool_use_xxx", "name": "...", "input": { } }
    ] }

    { "role": "user", "content": [ //role 仍是 "user"（对应 OpenAI API 里的 "tool" 角色）
        { "type": "tool_result", "tool_use_id": "tool_use_xxx", "content": "..." }
    ] }


    { "role": "assistant", "content": [
        { "type": "thinking", "thinking": "..." },
        { "type": "text", "text": "..." }
    ] }  // content 也可直接用字符串 "..."

agent_loop
    ...
```
