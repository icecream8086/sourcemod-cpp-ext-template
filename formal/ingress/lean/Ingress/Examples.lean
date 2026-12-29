import Ingress.Safety

/-!
# 具体有限实例：环境、请求、动作、结果函数

用于 `Nonvacuity.lean`（正例可达见证）与 `Defects.lean`（缺陷变体反例）的共享具体数据。

环境 `envTwo` 模拟真实能力矩阵的形状（游戏无关）：

* provider 0（“host callback”风格）：`(kind=1, Observe, async)` 与 `(kind=5, Observe, sync)`；
* provider 1（“typed hook”风格）：`(kind=6, Intercept, sync)`。

`envConflict` 把同一个可信 provider 注册两次，用来展示“每个 (kind, mode) 唯一 provider”
冲突。所有 `resolve/supports/planCheck` 断言都用内核 `decide`（非 `native_decide`）验证。
-/

namespace Ingress

/-! ## capability 与 provider 环境 -/

def capClient : Cap := ⟨1, .observe, false⟩
def capFrame : Cap := ⟨5, .observe, true⟩
def capHook : Cap := ⟨6, .intercept, true⟩
def capExtra : Cap := ⟨9, .observe, false⟩

def hostProvider : Provider :=
  { verified := true, available := true, caps := [capClient, capFrame] }

def hookProvider : Provider :=
  { verified := true, available := true, caps := [capHook] }

/-- 正常双 provider 环境（无冲突、全部可信）。 -/
def envTwo : List Provider := [hostProvider, hookProvider]

/-- 冲突环境：两个可信 provider 同时声明 `(1, Observe)`。 -/
def envConflict : List Provider := [hostProvider, hostProvider]

/-- 含一个不可用 provider 的环境：安装仍按逐 capability 解析（不因无关 provider 失败而
静默替代或阻塞）。 -/
def envWithBad : List Provider :=
  [hostProvider, { verified := false, available := true, caps := [] }, hookProvider]

/-! ## 请求、计划、token、事件 -/

def reqHost (point session : Nat) (handler : Option Nat) : InstallReq :=
  { point := point, session := session, caps := [capClient, capFrame], handler := handler }

def reqHook (point session : Nat) (handler : Option Nat) : InstallReq :=
  { point := point, session := session, caps := [capHook], handler := handler }

def reqMixed (point session : Nat) (handler : Option Nat) : InstallReq :=
  { point := point, session := session, caps := [capClient, capHook], handler := handler }

/-- 请求里带一个不支持的模式（`Intercept` 无 provider 声明）。 -/
def reqUnsupported (point session : Nat) : InstallReq :=
  { point := point, session := session, caps := [⟨6, .observe, false⟩], handler := none }

/-- 异步 Intercept（格式非法的 capability）。 -/
def reqAsyncIntercept (point session : Nat) : InstallReq :=
  { point := point, session := session, caps := [⟨6, .intercept, false⟩], handler := none }

/-- 同步位与 provider 提供的不一致（capClient 实际为 async，这里请求 sync=true）。 -/
def reqSyncMismatch (point session : Nat) : InstallReq :=
  { point := point, session := session, caps := [⟨1, .observe, true⟩], handler := none }

def planHost : List Group := [⟨0, [capClient, capFrame]⟩]
def planHook : List Group := [⟨1, [capHook]⟩]
def planMixed : List Group := [⟨0, [capClient]⟩, ⟨1, [capHook]⟩]

def tokA : Token := ⟨1, 7, 1⟩   -- point 1, session 7, install 1
def tokB : Token := ⟨1, 7, 2⟩   -- 重装后的新 token
def tokHook : Token := ⟨2, 9, 1⟩
def tokQuar : Token := ⟨3, 11, 1⟩
def tokFault : Token := ⟨4, 12, 1⟩

def evClient (tok : Token) (payload : Nat) : Event :=
  { token := tok, kind := 1, mode := .observe, payload := payload }

def evFrame (tok : Token) (payload : Nat) : Event :=
  { token := tok, kind := 5, mode := .observe, payload := payload }

def evHook (tok : Token) (payload : Nat) : Event :=
  { token := tok, kind := 6, mode := .intercept, payload := payload }

/-! ## 环境非确定性输入（provider 调用结果 / handler reply） -/

def okAll : Nat → Bool := fun _ => true

/-- handler 1 得 `r1`、handler 2 得 `r2`，其余 handler 得 `Ignore 0`。 -/
def replyAB (r1 r2 : Reply) : Nat → Reply :=
  fun h => if h = 1 then r1 else if h = 2 then r2 else .verdict ⟨.ignore, 0⟩

def vIgnore : Reply := .verdict ⟨.ignore, 0⟩
def vOverride (r : Nat) : Reply := .verdict ⟨.override, r⟩
def vSupercede (r : Nat) : Reply := .verdict ⟨.supercede, r⟩
def vThrow : Reply := .threw
def vInvalid : Reply := .invalid

/-! ## 动作 -/

def aInstallHost (point session handler : Option Nat) : Act :=
  .install { point := point.getD 1, session := session.getD 7, caps := [capClient, capFrame],
             handler := handler } planHost okAll okAll

/-- 更直接的构造：host 安装动作（point 1, session 7）。 -/
def aReqHost1 : Act := .install (reqHost 1 7 (some 1)) planHost okAll okAll
def aReqHost1Reinstall : Act := .install (reqHost 1 7 (some 1)) planHost okAll okAll
def aReqHook2 : Act := .install (reqHook 2 9 (some 1)) planHook okAll okAll
def aSubHook2 : Act := .subscribe ⟨2, 9, 1⟩ capHook (some 2)

def aUninstall (tok : Token) : Act := .uninstall tok okAll
def aPostClient1 : Act := .post (evClient ⟨1, 7, 1⟩ 42)
def aDrainAll : Act := .drain 100 (replyAB (vSupercede 99) (vIgnore))

/-- 安装 mixed 计划：provider 0 安装成功、provider 1 安装失败（iok 1 = false）；
回滚时 `uok` 决定 provider 1 的 Uninstall 是否也失败。 -/
def aMixedInstall (point session : Nat) (iok1 uok1 : Bool) : Act :=
  .install (reqMixed point session (some 1)) planMixed
    (fun p => if p = 1 then iok1 else true)
    (fun p => if p = 1 then uok1 else true)

/-! ## 具体解析/计划断言（全部由内核 `decide` 验证） -/

theorem hostProvider_ok : hostProvider.ok = true := by decide
theorem hookProvider_ok : hookProvider.ok = true := by decide
theorem allOK_envTwo : allOK envTwo = true := by decide
theorem resolve_client : resolve envTwo 1 .observe = .unique 0 capClient := by decide
theorem resolve_frame : resolve envTwo 5 .observe = .unique 0 capFrame := by decide
theorem resolve_hook : resolve envTwo 6 .intercept = .unique 1 capHook := by decide
theorem resolve_unsupported : resolve envTwo 6 .observe = .unsupported := by decide
theorem resolve_conflict_envConflict :
    resolve envConflict 1 .observe = .conflict := by decide
theorem supports_client : supports envTwo capClient = true := by decide
theorem supports_hook : supports envTwo capHook = true := by decide
theorem requires_sync : supports envTwo capFrame = true := by decide
theorem planHost_ok : planCheck envTwo [capClient, capFrame].dedup planHost = true := by decide
theorem planHook_ok : planCheck envTwo [capHook].dedup planHook = true := by decide
theorem planMixed_ok : planCheck envTwo [capClient, capHook].dedup planMixed = true := by decide
theorem reqError_host : reqError envTwo [capClient, capFrame].dedup = none := by decide
theorem reqError_hook : reqError envTwo [capHook].dedup = none := by decide
theorem reqError_mixed : reqError envTwo [capClient, capHook].dedup = none := by decide

/-! ## 状态查询辅助（用于具体见证的 `decide` 断言） -/

def activeTokenOf (s : State) (p : Nat) : Option Token :=
  match s.hooks p with
  | some r => if r.active then some r.token else none
  | none => none

def activeRecordOf (s : State) (p : Nat) : Option Record :=
  match s.hooks p with
  | some r => if r.active then some r else none
  | none => none

def tokenOf (s : State) (p : Nat) : Option Token :=
  (s.hooks p).map Record.token

def activeFlagOf (s : State) (p : Nat) : Option Bool :=
  (s.hooks p).map Record.active

def subsCountOf (s : State) (p : Nat) : Option Nat :=
  match s.hooks p with
  | some r => some r.subs.length
  | none => none

def queuePayloads (s : State) : List Nat :=
  s.queue.map Event.payload

def reportOfDrain (s : State) (maxEvents : Nat) (reply : Nat → Reply) : Option Report :=
  match (drainExec s maxEvents reply).1 with
  | .ok r => some r
  | .err _ => none

def activeCapsOf (s : State) (p : Nat) : Option (List Cap) :=
  (activeRecordOf s p).map Record.caps

def groupPidsOf (s : State) (p : Nat) : Option (List Nat) :=
  (s.hooks p).map (fun r => r.groups.map Group.pid)

end Ingress
