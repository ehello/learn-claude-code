// main.cpp - s01 agent loop, C++ edition (Linux)
//
// The same agent as ../code.py, with C++ as the main
// program. A CPython interpreter is embedded in this process
// (pybind11/embed.h) purely so the Python-only libraries stay reachable:
//
//   dotenv / dagshub / mlflow  - no C++ equivalent exists
//   anthropic                  - Python-only SDK; mlflow.anthropic.autolog()
//                                patches it at the Python level, so the calls
//                                must go through the SDK to stay traced
//
// Everything else - configuration, tool schema, the tool_use loop, process
// execution, the REPL - is C++.
//
// Build:  see CMakeLists.txt in this directory.
// Run:    ANTHROPIC_API_KEY=... MODEL_ID=... ./build/s01_agent_loop

#include <pybind11/embed.h>
#include <pybind11/stl.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>

#include <cerrno>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifdef HAVE_READLINE
#include <readline/history.h>
#include <readline/readline.h>
#endif

namespace py = pybind11;
using namespace py::literals;

namespace {

constexpr int kTimeoutMs = 120000;
constexpr size_t kMaxOutput = 50000;
constexpr int kMaxTokens = 8000;

const char *kDangerous[] = {"rm -rf /", "sudo", "shutdown", "reboot", "> /dev/"};

// ---------------------------------------------------------------- utilities

std::string trim(const std::string &s) {
  const char *ws = " \t\n\r\f\v";
  size_t b = s.find_first_not_of(ws);
  if (b == std::string::npos) return "";
  return s.substr(b, s.find_last_not_of(ws) - b + 1);
}

std::string clip(const std::string &s, size_t n) {
  return s.size() <= n ? s : s.substr(0, n);
}

long long now_ms() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<long long>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

// Same contract as Python's input(): returns false on EOF (Ctrl-D).
bool read_query(const char *prompt, std::string &out) {
#ifdef HAVE_READLINE
  char *line = readline(prompt);
  if (!line) return false;
  out = line;
  if (!trim(out).empty()) add_history(line);
  free(line);
  return true;
#else
  std::cout << prompt << std::flush;
  return static_cast<bool>(std::getline(std::cin, out));
#endif
}

// ----------------------------------------------------------- tool execution

// Merge stdout and stderr into one pipe and poll it against a monotonic
// deadline, so the 120s cap is total wall time exactly like subprocess.run's
// timeout=120; overrunning children are killed as a whole process group.
std::string exec_capture(const std::string &command, bool *timed_out) {
  *timed_out = false;

  int fds[2];
  if (pipe(fds) != 0) return std::string("Error: pipe failed: ") + strerror(errno);

  pid_t pid = fork();
  if (pid < 0) {
    close(fds[0]);
    close(fds[1]);
    return std::string("Error: fork failed: ") + strerror(errno);
  }
  if (pid == 0) {
    close(fds[0]);
    dup2(fds[1], STDOUT_FILENO);
    dup2(fds[1], STDERR_FILENO);
    close(fds[1]);
    setpgid(0, 0);  // so a timeout can kill the whole group, not just sh
    execl("/bin/sh", "sh", "-c", command.c_str(), static_cast<char *>(nullptr));
    _exit(127);
  }

  close(fds[1]);
  std::string out;
  char buf[4096];
  const long long deadline = now_ms() + kTimeoutMs;
  for (;;) {
    long long remain = deadline - now_ms();
    if (remain <= 0) {
      kill(-pid, SIGKILL);
      *timed_out = true;
      break;
    }
    struct pollfd pfd{fds[0], POLLIN, 0};
    int n = poll(&pfd, 1, static_cast<int>(std::min<long long>(remain, 200)));
    if (n > 0) {
      ssize_t got = read(fds[0], buf, sizeof(buf));
      if (got > 0) {
        out.append(buf, static_cast<size_t>(got));
        continue;
      }
      break;  // EOF
    }
    if (n < 0 && errno != EINTR) break;
  }

  close(fds[0]);
  waitpid(pid, nullptr, 0);
  return out;
}

// Same contract as the Python run_bash: never throw, always return a string,
// reject the dangerous list before spawning anything.
std::string run_bash(const std::string &command) {
  for (const char *d : kDangerous) {
    if (command.find(d) != std::string::npos) return "Error: Dangerous command blocked";
  }
  bool timed_out = false;
  std::string out = trim(exec_capture(command, &timed_out));
  if (timed_out) return "Error: Timeout (120s)";
  return out.empty() ? "(no output)" : clip(out, kMaxOutput);
}

// ------------------------------------------------------------------- tracing
//
// @mlflow.trace is a decorator and cannot wrap a C++ function, so spans are
// opened explicitly. mlflow.start_span is a context manager; RAII maps onto
// __enter__ / __exit__ exactly.
class Span {
 public:
  Span(const py::object &mlflow, const std::string &name)
      : cm_(mlflow.attr("start_span")("name"_a = name)) {
    cm_.attr("__enter__")();
  }
  ~Span() {
    try {
      cm_.attr("__exit__")(py::none(), py::none(), py::none());
    } catch (const py::error_already_set &) {
      // never throw from a destructor
    }
  }
  Span(const Span &) = delete;
  Span &operator=(const Span &) = delete;

 private:
  py::object cm_;
};

// ------------------------------------------------------------- agent runtime

// Holds the Python-side objects this program cannot implement itself.
struct Runtime {
  py::object mlflow;
  py::object client;
  std::string model;
  std::string system;
  py::list tools;
};

Runtime init_runtime() {
  Runtime rt;

  py::module_::import("dotenv").attr("load_dotenv")("override"_a = true);

  py::module_::import("dagshub").attr("init")(
      "repo_owner"_a = "ehello", "repo_name"_a = "echarts-test", "mlflow"_a = true);

  rt.mlflow = py::module_::import("mlflow");
  rt.mlflow.attr("set_experiment")("echarts-test");
  rt.mlflow.attr("openai").attr("autolog")();
  rt.mlflow.attr("anthropic").attr("autolog")();

  const char *base_url = std::getenv("ANTHROPIC_BASE_URL");
  if (base_url && *base_url) {
    // Mirrors code.py: a custom gateway must not receive the OAuth token.
    py::module_::import("os").attr("environ").attr("pop")("ANTHROPIC_AUTH_TOKEN",
                                                          py::none());
  }
  py::object anthropic = py::module_::import("anthropic").attr("Anthropic");
  rt.client = (base_url && *base_url) ? anthropic("base_url"_a = base_url) : anthropic();

  const char *model = std::getenv("MODEL_ID");
  if (!model) throw std::runtime_error("MODEL_ID is not set");
  rt.model = model;

  char cwd[4096];
  if (!getcwd(cwd, sizeof(cwd))) std::strcpy(cwd, ".");
  rt.system = std::string("You are a coding agent at ") + cwd +
              ". Use bash to solve tasks. Act, don't explain.";

  // Tool definition: just bash. Same JSON schema, built as a Python dict.
  py::dict schema("type"_a = "object",
                  "properties"_a = py::dict("command"_a = py::dict("type"_a = "string")),
                  "required"_a = py::make_tuple("command"));
  rt.tools = py::list();
  rt.tools.append(py::dict("name"_a = "bash", "description"_a = "Run a shell command.",
                           "input_schema"_a = schema));
  return rt;
}

// The core pattern: a while loop that calls tools until the model stops.
void agent_loop(Runtime &rt, py::list messages) {
  Span loop_span(rt.mlflow, "agent_loop");

  for (;;) {
    py::object response = rt.client.attr("messages").attr("create")(
        "model"_a = rt.model, "system"_a = rt.system, "messages"_a = messages,
        "tools"_a = rt.tools, "max_tokens"_a = kMaxTokens);
    py::object content = response.attr("content");

    // Append assistant turn
    messages.append(py::dict("role"_a = "assistant", "content"_a = content));

    // If the model didn't call a tool, we're done
    py::object stop_reason = response.attr("stop_reason");
    if (!py::isinstance<py::str>(stop_reason) ||
        stop_reason.cast<std::string>() != "tool_use") {
      return;
    }

    // Execute each tool call, collect results
    py::list results;
    for (py::handle block : content) {
      if (block.attr("type").cast<std::string>() != "tool_use") continue;

      std::string command = block.attr("input")["command"].cast<std::string>();
      std::cout << "\033[33m$ " << command << "\033[0m" << std::endl;

      std::string output = run_bash(command);
      std::cout << clip(output, 200) << std::endl;

      results.append(py::dict("type"_a = "tool_result",
                              "tool_use_id"_a = block.attr("id"),
                              "content"_a = output));
    }

    // Feed tool results back, loop continues
    messages.append(py::dict("role"_a = "user", "content"_a = results));
  }
}

// Print the model's final text response.
void print_final_text(const py::object &content) {
  if (!py::isinstance<py::list>(content)) return;
  for (py::handle block : content) {
    if (py::hasattr(block, "type") && block.attr("type").cast<std::string>() == "text")
      std::cout << block.attr("text").cast<std::string>() << std::endl;
  }
}

void repl(Runtime &rt) {
  Span main_span(rt.mlflow, "main");

  std::cout << "s01: Agent Loop (C++)" << std::endl;
  std::cout << "Enter a question, press Enter to send. Type q to quit.\n" << std::endl;

  py::list history;
  for (;;) {
    std::string query;
    if (!read_query("\033[36ms01 >> \033[0m", query)) break;  // EOF / Ctrl-D

    std::string trimmed = trim(query);
    std::transform(trimmed.begin(), trimmed.end(), trimmed.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    if (trimmed == "q" || trimmed == "exit" || trimmed.empty()) break;

    history.append(py::dict("role"_a = "user", "content"_a = query));
    agent_loop(rt, history);

    print_final_text(history[history.size() - 1]["content"]);
    std::cout << std::endl;
  }
}

}  // namespace

int main() {
  py::scoped_interpreter guard{};  // owns the GIL for this (single) thread

  try {
    Runtime rt = init_runtime();
    py::object run = rt.mlflow.attr("start_run")();
    run.attr("__enter__")();
    try {
      repl(rt);
    } catch (...) {
      run.attr("__exit__")(py::none(), py::none(), py::none());
      throw;
    }
    run.attr("__exit__")(py::none(), py::none(), py::none());
  } catch (const py::error_already_set &e) {
    std::cerr << "Python error: " << e.what() << std::endl;
    return 1;
  } catch (const std::exception &e) {
    std::cerr << "Error: " << e.what() << std::endl;
    return 1;
  }
  return 0;
}
