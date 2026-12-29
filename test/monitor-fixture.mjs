// Integration counterpart for Qt Test. All jobs use a local fixture, never a paid model.
import { fileURLToPath } from "node:url";
import { join } from "node:path";
import { mkdirSync, writeFileSync } from "node:fs";
import { randomUUID } from "node:crypto";
import { spawn } from "node:child_process";
import { once } from "node:events";
import assert from "node:assert/strict";
import { StdioServerTransport } from "@modelcontextprotocol/sdk/server/stdio.js";
import { Client } from "@modelcontextprotocol/sdk/client/index.js";
import { StdioClientTransport } from "@modelcontextprotocol/sdk/client/stdio.js";
import { makeServer } from "../dist/tools.js";
import { connectMonitor } from "../dist/monitor.js";
import { configFrom } from "../dist/config.js";
import { TaskManager } from "../dist/taskManager.js";
import { expectGone, until } from "./helpers.mjs";
const self = fileURLToPath(import.meta.url);
const dir = process.env.CODEX_MONITOR_DIR;

async function mockJob() {
  let prompt = "";
  process.stdin.setEncoding("utf8");
  for await (const part of process.stdin) prompt += part;
  const emit = event => console.log(JSON.stringify(event));
  const resume=process.argv.includes("resume");
  const thread_id=resume ? process.argv.at(-2) : randomUUID();
  const timestamp=new Date().toISOString();
  const folder=join(process.argv[3],"sessions",...timestamp.slice(0,10).split("-"));
  mkdirSync(folder,{recursive:true});
  const turn_id=randomUUID();
  const payload={turn_id,model:"gpt-6.3-astra",effort:prompt.includes("[hold]")?"low":"medium",
    sandbox_policy:{type:prompt.includes("[hold]")?"read-only":"workspace-write"},
    permission_profile:{network:"restricted"},approval_policy:"on-request"};
  const record=(time,p)=>JSON.stringify({timestamp:time,type:"turn_context",payload:p})+"\n";
  const usage=prompt.includes("[hold]")
    ? {input_tokens:188518,cached_input_tokens:170375,output_tokens:4833,reasoning_output_tokens:9,total_tokens:193351}
    : {input_tokens:23618,cached_input_tokens:12160,output_tokens:1705,reasoning_output_tokens:250,total_tokens:25323};
  const counter=(id,usage)=>JSON.stringify({timestamp,type:"token_usage_record",
    payload:{turn_id:id,thread_id,session_id:thread_id,turn_token_usage:usage,
      thread_token_usage:{total_tokens:999999},usage:{total_tokens:99}}})+"\n";
  if (!process.argv.includes("--ephemeral")) {
    writeFileSync(join(folder,"rollout-test-"+thread_id+".jsonl"),
      record("2020-01-01T00:00:00.000Z",{model:"previous-turn"})+record(timestamp,payload)+
      counter(turn_id,{total_tokens:500})+counter(turn_id,usage)+counter(randomUUID(),{total_tokens:666666}));
  }
  emit({ type: "thread.started", thread_id });
  emit({ type: "turn.started" });
  emit({ type: "item.completed", item: { type: "agent_message", text: "正在检查工作区中的变更。", phase: "commentary" } });
  emit({ type: "item.started", item: { type: "command_execution", command: "git status --short" } });
  emit({ type: "item.completed", item: { type: "command_execution", exit_code: 0, aggregated_output: " M src/config.ts\n M src/taskManager.ts" } });
  if (prompt.includes("[hold]")) {
    const child = spawn(process.execPath, ["-e","setTimeout(()=>{}, 75000)"], { stdio:"ignore", windowsHide:true });
    writeFileSync("pids.json",JSON.stringify([process.pid,child.pid]));
    setTimeout(() => {},75000);
  } else if (prompt.includes("[fail]")) {
    console.error("Fixture diagnostic");
    emit({ type:"turn.failed",error:{message:"Fixture failure"} });
    process.exitCode=1;
  } else {
    const text = "已完成检查，所有测试均通过。";
    writeFileSync(process.argv[process.argv.indexOf("-o")+1],text);
    emit({type:"item.completed",item:{type:"agent_message",text,phase:"final_answer"}});
    // A resumed CLI can return whole-thread totals even though the rollout
    // has a separate counter for just this turn.
    emit({type:"turn.completed",usage:resume ? {
      input_tokens:3297069,cached_input_tokens:3222932,output_tokens:15604,reasoning_output_tokens:2650
    } : usage});
  }
}

async function worker() {
  const tasks = new TaskManager(configFrom(process.env),{ file:process.execPath,prefix:[self,"--mock",dir] },undefined,dir);
  const bridge = connectMonitor(tasks);
  const server = makeServer(tasks);
  process.stdin.once("end",async ()=>{
    await tasks.close();
    bridge.close();
    await server.close();
  });
  await server.connect(new StdioServerTransport());
}

async function connect(project, name) {
  const cwd = join(dir,project);
  mkdirSync(cwd,{recursive:true});
  const t = new StdioClientTransport({
    command:process.execPath,args:[self,"--worker"],
    env:{ CODEX_MONITOR_DIR:dir,CODEX_LOG_DIR:join(dir,"logs"),CODEX_ALLOWED_ROOTS:cwd },
  });
  const client = new Client({name,version:"1"});
  await client.connect(t);
  return {
    cwd, client,
    async call(name, args) { return (await client.callTool({name,arguments:args})).structuredContent; },
    async run(prompt, options={}, name="codex_exec") {
      return this.call(name,{cwd,prompt,...options});
    },
    async state(id) {return this.call("codex_task_status",{task_id:id});}
  };
}

async function run() {
  const end = once(process.stdin,"end");
  process.stdin.resume();
  const a = await connect("codex-cli-mcp", "antigravity");
  const b = await connect("GodotTCP", "claude-code");
  try {
    await a.run("为任务调度模块补充回归测试",{session_id:randomUUID()},"codex_resume");
    await b.run("验证移动端输入事件",{ephemeral:true,model:"gpt-6.3-astra",effort:"medium"});
    await b.run("检查场景资源依赖\n[fail]");
    await a.run("审查命名管道与任务取消逻辑",{},"codex_review");
    const first=await a.run("优化多实例任务调度与日志展示\n[hold]",{wait_seconds:0});
    const other=await b.run("使用 GodotTCP 验证战斗特效\n[hold]",{wait_seconds:0,ephemeral:true,model:"gpt-6.3-astra",effort:"high"});
    await until(async()=> (await a.state(first.task_id)).session_id && (await b.state(other.task_id)).session_id);
    console.log("ready");
    await end;
    const stateA=await a.state(first.task_id);
    const stateB=await b.state(other.task_id);
    assert.equal(stateA.status,"cancelled");
    assert.equal(stateB.status,"running");
    const {readFileSync}=await import("node:fs");
    await expectGone(JSON.parse(readFileSync(join(a.cwd,"pids.json"),"utf8")));
    console.log("PASS targeted cancellation and process tree exit");
  } finally {
    await Promise.all([a.client.close(),b.client.close()]);
  }
}

if (process.argv[2]==="--worker") await worker();
else if (process.argv[2]==="--mock") await mockJob();
else await run();
