# 活性/公平性模型层（基于 Callbacks 回调票号/资源/排空/句柄模型）

> 状态：形式规格（抽象模型活性，不建模真实时间/调度器实现）。仅本轮新层，只写
> `formal/progress/lean/**`；不修改旧 formal/CMake/核心模板，不接 CI。
> 活性/公平性是模型级条件性质：不承诺物理时钟/引擎 tick 吞吐，也不把 worker/调度
> 器的实际实现当作已证明；不涉及机器整数/C++/线程/内存模型。
>
> **注（字面活性形式）**：下文 §1.2 的“从某 N 起持续 Enabled + WeakFair”
> 字面提交活性形式对成功后立即自禁用的 `TryCommit` 假设联合不可满足，已形式证明为空真
> （`not_stably_enabled_tryCommit_of_weakFair`）。该字面定理现名
> `commitLiveness_continuousEnabled_vacuous`（旧名 `commitLiveness`）；字面稳定门禁推论
> 现名 `commitLiveness_of_stableGate_vacuous`（旧名 `commitLiveness_of_stableGate`）。
> 可用且可满足的非空提交活性是 `commitLiveness_until_taken`（“在首次被选之前门禁保持”）
> 与组合版 `worker_then_commit`；不承诺无条件提交活性。细节见本目录
> `lean/README.md` 与 `lean/RESULTS.md`。

## 1. 目标

在已完成并验证的 `formal/callbacks/lean` 状态机（含 12 命令、票号/payload、资源/
排空/`AllowOverlap`、句柄/epoch、显式错误、四上界）之上，补上**条件活性/公平性**
模型与证明。不改 Callbacks 的状态/动作定义；通过真实 import 使用其
`State/Config/Cmd/exec/step` 等。定义无限执行（命令流 + 状态流）、标准弱公平
选择与 worker 完成公平假设，证明以下模型级活性定理：

1. **任务完成活性（WorkerCompletionLiveness）**：
   - 公平假设 `WorkerFair`：对任意时刻 n、任务 j，若 `jobState[j]=pending`，则未来
     某时刻 m≥n 会选择一个携带当时票号 `jobTicket[j]` 的
     `Complete(j, ticket, payload)` 事件命令（worker 最终投递匹配本任务的完成
     事件；可延迟、可乱序，不假设具体延迟上界）。
   - 证明：任意时刻 pending 的 job j，未来某时刻 m≥n 必然达到 `jobState[j]=done`
     （即使期间发生旧会话 Detach/句柄失效/epoch 推进；Complete 只检查 pending∧
     票号，按 Callbacks 规则）。若在完成前就被其它动作改变，只可能是接受匹配
     Complete 先变 done；证明 pending 只能经接受 Complete 离开 pending。
2. **提交活性（CommitLiveness，条件性）**：
   - 公平假设 `WeakFair`：对任意具体命令 a，若从某 N 起在所有时刻 n≥N 都
     `Enabled(s n, a)`（执行返回 Ok/成功），则存在 n≥N 选择命令 a 且执行成功
     （标准弱公平）。
   - 证明：若从某 N 起 `TryCommit(p,g,j)` 在状态流上持续 Enabled（即活动会话、
     done、jobPlugin/owner p,g、捕获句柄 Valid、accepted payload 持续成立），则在
     弱公平下未来某时刻执行 `TryCommit(p,g,j)`：`mem` 变为
     `commit payload mem`、`lastCommit=(p,g,h)`、jobState=idle/owner/payload 清空、
     票号保留；此后再执行同样命令不再写/已 disabled。
   - 可给 worker+稳定门禁组合结论：若某 job 在 n 时 pending、WorkerFair 保证其
     完成，且完成之后从某点起 TryCommit guard 持续成立并满足该 TryCommit 的
     弱公平，则最终提交（注意：requires environment 不破坏活动会话/句柄/任务归属；
     模型不承诺无条件活性，因为环境可在任意时刻 Detach/Bind/NewEpoch/DetachSession
     使门禁失效）。
3. **排空→重新挂载活性（DrainAttachLiveness，模型级实质结论）**：
   - 在任意满足 `WeakFair` 的无限执行中，若某时刻 n0 有 `active[p]=0` 且
     `sessGen[p] < maxSessGen`（上界未耗尽），则未来某时刻 active[p]>0（成功挂载
     新代），假设弱公平适用于 `Attach(p)` 及对每个 `g∈draining[p](n0)`（或所有 g）
     的 `FinishDrain(p,g)` 命令。
   - 证明思路：当 active[p]=0 且 Attach 未发生前，只有 Attach 能改 active；
     若 allowOverlap=false 且 draining 非空，Attach 禁用，Detach/Register/
     Unregister 等不活动动作无法新增/移除 draining；每个已 Draining 代 g 的
     FinishDrain(p,g) 持续 Enabled 直到被选择，由弱公平逐个移出 draining 进 dead；
     draining 初始为有限 Finset，取有限个发生时间的最大值得到最终 draining 为空；
     此后 `Attach(p)`（active=0、上界未满、allowOverlap 任意）持续 Enabled，由弱
     公平被选择并成功把 active[p] 置为新代。AllowOverlap=true 时 Attach 原本就
     Enabled，弱公平直接给出。证明需处理：其他插件/动作交错不影响 p 的分量；
     任何新 DetachSession 在 active=0 时无效；Attach 一旦发生已完成目标。
4. **完成记录清理活性（ReclaimLiveness，条件性，可选但推荐）**：
   - 对 job j 处于 done、owner 为 p,g 的时刻，若从某 N 起该 job 一直 done，则
     `ReclaimDone(p,g,j)` 一直 Enabled（不要求 active）；若 `WeakFair` 包含该
     ReclaimDone（以及可选 TryCommit），则在 TryCommit 成功消费或 ReclaimDone
     被选择后，job 最迟在某时离开 done（变 idle）。说明若 TryCommit 先成功，也算
     离开 done；若两者都不被公平调度，环境可永久占着 done，故非无条件。
   - 必须明确区分已完成的“可达性/有限步”与“公平无限执行”：公平是显式环境假设，
     非空真；所有定理应允许给出反例说明去掉对应公平假设/门禁稳定性后结论不成立
     （例如：一个持续选择无关动作的命令流不满足 WeakFair Attach，则 active=0 可
     永远保持；或环境在 TryCommit 前 DetachSession 使其 disabled，故无条件提交
     活性不成立）。

## 2. 公开定义（建议；agent 可细化但须保留语义）

- 继续使用 Callbacks 的 `Config`（`allowOverlap, maxSessGen, maxSlotGen, maxEpoch,
  maxTicket, commit`）与 `Cmd`（12 命令构造）。`State` 为 Callbacks 状态。
- 无限执行 `Trace`：
  - `cmd : Nat → Cmd`、`st : Nat → State`；
  - `Executes cfg cmd st`：`st 0` 是某个初始状态（可由指定 `s0` 开始，或
    `Callbacks.State.init` 加 job 初始；采用 `s0 : State` 对任意合法初态，定理不
    要求仅 init，但说明）；对所有 n，`st (n+1) = (Callbacks.exec cfg (cmd n)
    (st n)).state`（具体 API 名字以 Callbacks 源码为准；若 `step` 是纯状态函数
    用 `step cfg (st n) (cmd n)`）。
  - `Enabled st a := ∃ reply, exec cfg ... = Ok reply`（或按 Callbacks reply/step 判定
    成功；需与 Core 一致；Error 均禁用；失败 stutter 不算启用）。
  - `WeakFair st cmd a := ∀ N, (∀ n ≥ N, Enabled (st n) a) → ∃ n ≥ N, cmd n = a`。
  - `WorkerFair st cmd := ∀ n j t, st n 中 jobState j=pending ∧ t=jobTicket j →
    ∃ m ≥ n, ∃ payload, cmd m = Cmd.complete j t payload`（可取 payload 任意）。
  - `EventuallyFrom st n P := ∃ m ≥ n, P (st m)`。
- 需要证明所有定义/定理与 `Callbacks` 真实状态机一致，不重写另一套。
- 自由选择一个统一结论结构；须给出至少上述 1–3（及可选 4）的命名定理与从
  `Callbacks` 的真实导入（`lakefile.toml` require `smcpp-callbacks-lean` 相对 path
  `../../callbacks/lean`）。如果 Callbacks 的 `exec` 参数顺序/字段名不同，按实际
  API 适配；禁用 direct write 与该模型无关（Callbacks 没有）。

## 3. 非目标 / 边界

- 不建模真实时间、tick、延迟上界、吞吐、尾延迟、优先级反转、线程/内存序；
  WorkerFair/WeakFair 是环境/调度假设，不证明具体调度器满足它们。
- 不证明无条件活性：环境可永久 Detach/NewEpoch/Bind、永不投递事件或不公平选择
  其他动作；证明只给条件性结论并给非空/反例说明前提不可省。
- 不改变 Callbacks 的安全模型/Definition；不修改旧 Lean/TLA 模型；不重证机器
  整数/上界耗尽后的活性（上界满时 Attach/Submit 等被禁用，相关结论都带
  `sessGen<max` 等前提；任务票号耗尽不承诺 Submit）。
- 不含 TLA+ 新模型（用户当前只以 Lean 为主证据）；不接 CMake/CI/发布/PR。

## 4. 验证与边界

* Lean 项目：`formal/progress/lean/`；在调整 Lake 的 `cslib`/依赖模型路径后执行
  `lake build` 与 `lake env lean Progress/Axioms.lean`。
* 177 条 theorem/lemma 与 35 个 def/abbrev/instance 一并接受公理审计（共 212 条打印），
  仅使用 Lean 标准公理子集；无 `sorry`/自定义 `axiom`/`native_decide`。详细分布见
  `lean/RESULTS.md`。
* 所有活性结论都带显式公平/门禁前提：`WorkerFair`（pending 任务最终被匹配完成）是
  环境假设，不证明具体调度器满足；`TryCommit` 提交成功后自禁用，因此不存在无条件
  “持续启用”活性。`AllowOverlap=true/false` 下的排空挂载活性依赖 `FinishDrain`
  公平和上界前提，回收活性依赖回收启用。
* 不建模真实时间、tick、延迟上界、吞吐、线程/内存序、C++ 或机器整数；不声称具体
  worker/调度器满足公平性，也不把模型结论当作物理时间活性保证。
