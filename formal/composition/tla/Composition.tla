---------------------------- MODULE Composition ----------------------------
(***************************************************************************)
(* 组合提交门禁协议（热重载会话代次 × 世代句柄/epoch × 任务归属）的       *)
(* PlusCal -> TLA+ 有限模型。规格来源：formal/composition/SPEC.md（下称    *)
(* SPEC）。本模型是提交相关投影，不重证热重载的资源槽/AllowOverlap/        *)
(* FinishDrain，也不重证句柄模型的全部幽灵引理；见 SPEC §1、§6。           *)
(*                                                                         *)
(* 有限实例可用下列工具检查：                                              *)
(*   pcal.trans 1.11（翻译并恢复 @type 注释）；                            *)
(*   TLC 2.19（显式状态穷尽，所有运行 `-workers auto`）；                   *)
(*   Apalache 0.63.0（有界符号检查；缩小实例 --length 由 TLC DOT/BFS 的    *)
(*   最大最短距离覆盖，见 RESULTS.md）。                                    *)
(*                                                                         *)
(* 范围（SPEC §2–§4）：                                                     *)
(*   - 单主线程串行状态机：一个 PlusCal 进程通过 `either` 在每一步选择      *)
(*     Attach / DetachSession / Bind / DetachHandle / NewEpoch / Submit /   *)
(*     Complete / ReclaimDone / TryCommit 之一（含全部有效参数域），无       *)
(*     FAIR/SF/WF，不证明活性。Complete 是可在任意时刻交错的主线程事件。 *)
(*   - 有限实例常量：Plugins / Slots / Jobs / Ops / MaxSessGen /           *)
(*     MaxSlotGen / MaxEpoch 与三个缺陷开关。SessGens=1..MaxSessGen，      *)
(*     SlotGens=1..MaxSlotGen，Epochs=0..MaxEpoch。所有 with 参数域都只是 *)
(*     这些有界集合：g=0、h.gen=0、h.epoch>MaxEpoch、h.slot="" 以及越界   *)
(*     token 不作为调用参数出现（SPEC §6.7）。达到界后 Attach/Bind/        *)
(*     NewEpoch 走显式 skip（有界截断/fail-closed 的抽象）；不建模回绕。   *)
(*   - 领域状态 mem 抽象为提交过的 Op 标签集合：Commit(op,m)=m∪{op}（纯    *)
(*     全函数、有限值域）。它只是 Lean 任意纯 commit 的一个具体实例；       *)
(*     本模型不证明任意 Sigma/commit 的结论。memRef 是只按 SPEC 全部      *)
(*     三条件都成立的提交更新的参考域状态。                                 *)
(*   - 幽灵/参考量（不参与业务守卫）：                                     *)
(*       memRef        只在完整门禁（SessionActive ∧ done/owner 匹配 ∧    *)
(*                     ValidHandle）成功时随实际提交同步；用于 C5–C7 的    *)
(*                     “只有完整门禁提交才改变域状态”状态见证。             *)
(*       lastCommit    幽灵量：初始 none；成功 TryCommit 设为提交时的      *)
(*                     owner 三元组 (p,g,h)；成功 Attach/DetachSession/     *)
(*                     Bind/DetachHandle/NewEpoch 清 none；其余动作不改。   *)
(*                     C4 检查 none 或当前满足 SessionActive ∧ ValidHandle。*)
(*       lastCommitRef 按 SPEC 更新的参考 lastCommit：仅完整门禁的       *)
(*                     TryCommit 设置、成功生命周期迁移清除、其他不改；    *)
(*                     `lastCommit = lastCommitRef` 是 C5–C7 的参考见证。   *)
(*   - 任务所有者 jobOwner[j] = (p,g,h)：h 是 Submit 时捕获的句柄记录，    *)
(*     Complete/ReclaimDone/TryCommit 都不从 slot 当前值重拼 h。idle 时     *)
(*     owner 规范清为 NoneOwner。                                          *)
(*                                                                         *)
(* 动作（SPEC §3）：                                                        *)
(*   Attach(p)           active[p]=0 ∧ sessGen[p]<MaxSessGen 时 g:=sessGen[p]+1 *)
(*                       active[p]:=g、sessGen[p]:=g、清 lastCommit/Ref；    *)
(*                       否则显式 skip（不覆盖活动会话）。                  *)
(*   DetachSession(p,g) 仅 SessionActive(p,g)；active[p]:=0、清 lastCommit/ *)
(*                       Ref；不动 sessGen；否则 skip。                     *)
(*   Bind(s)             live[s]=FALSE ∧ gen[s]<MaxSlotGen 时 gen+1、live  *)
(*                       TRUE、清 lastCommit/Ref；否则 skip（不覆盖活着）。 *)
(*   DetachHandle(s,g)   live[s] ∧ gen[s]=g 时 live:=FALSE（保留 gen）、清  *)
(*                       lastCommit/Ref；否则 skip。                        *)
(*   NewEpoch()          epoch<MaxEpoch 时 epoch+1、清 lastCommit/Ref；     *)
(*                       否则 skip；不动 live/gen/mem/会话/任务。           *)
(*   Submit(p,g,s,hg,he,j) 仅 SessionActive(p,g) ∧ jobState[j]=idle ∧      *)
(*                       ValidHandle(h=[s,hg,he])；置 pending、owner=      *)
(*                       (p,g,h)；不改 mem/lastCommit/Ref。                *)
(*   Complete(j)         仅 pending -> done；owner/h 保留；不改 mem/        *)
(*                       lastCommit/Ref；可迟到。                           *)
(*   ReclaimDone(p,g,j)  仅 done ∧ owner[j].p=p ∧ owner[j].g=g；置 idle、  *)
(*                       owner 清 NoneOwner；不要求会话活动；不改 mem/      *)
(*                       lastCommit/Ref；pending 不可回收。                 *)
(*   TryCommit(p,g,j,op) 正确配置：仅 SessionActive(p,g) ∧ done ∧         *)
(*                       owner[j]=(p,g,h) ∧ ValidHandle(h) 时              *)
(*                       mem:=Commit(op,mem)、lastCommit:=owner[j]、       *)
(*                       jobState[j]:=idle、owner[j]:=NoneOwner；否则显式  *)
(*                       skip（整状态恒等）。                               *)
(*                                                                         *)
(* 缺陷开关（默认 FALSE；正确 cfg 全部显式 FALSE；缺陷只在 TryCommit）：    *)
(*   DefectSkipSessionGate  TryCommit 去掉 SessionActive 会话门禁，仍检查  *)
(*                         done、owner 匹配与完整 ValidHandle(h)。          *)
(*   DefectSkipHandleGate   TryCommit 去掉整个 ValidHandle(h) 门禁，仍检查  *)
(*                         会话、done 与 owner 匹配（h 仍取 owner 捕获值）。 *)
(*   DefectSkipEpochGate    TryCommit 只去掉 epoch 相等项；仍检查 live、   *)
(*                         gen 相等、gen>0、会话、done、owner。             *)
(*   Submit/Complete/ReclaimDone/生命周期动作在所有配置都保持正确守卫。   *)
(*   memRef/lastCommitRef 只在完整 SPEC 门禁成立时才更新，缺陷提交只改实际 *)
(*   mem/lastCommit，故会同时违反 C4 与参考等式。                           *)
(*                                                                         *)
(* 安全不变量（SPEC §4）：StateRanges、C1_SessionAccounting、              *)
(*   C2_HandleAccounting、C3_JobAccounting、C4_LastCommitSound、           *)
(*   C7_NoBackdoorCommit；Safety 为它们的合取。SuccessWitness 用于单独     *)
(*   可达性配置（证明不是恒拒绝/空真）；几个 No*LastCommit 诊断不变量不在 *)
(*   Safety 中，只用于在缺陷配置上定向取得旧代/旧 gen/旧 epoch 反例。     *)
(*   C2 的 gen/epoch 单调与“曾有效句柄永久失效”是动作级性质：只有 Bind  *)
(*   成功使 gen+1、只有 NewEpoch 成功使 epoch+1，ValidHandle 要求两者等于  *)
(*   当前值；本模型不引入 everValid/retired 历史幽灵逐对再证（沿用        *)
(*   formal/handles/tla 的结论，见 RESULTS.md 的 C2 边界说明）。           *)
(*   C5–C7 的“无效动作整状态恒等”由每个动作的显式 else skip 分支与        *)
(*   TLC 穷尽/TLC+Apalache 检查；TLC 的 BFS 反例轨迹与状态图见 RESULTS。   *)
(*                                                                         *)
(* PlusCal 源码在下；其后的 BEGIN/END TRANSLATION 标记之间由 pcal.trans    *)
(* 生成。Apalache 需要 VARIABLES 上的 @type 注释；重新翻译后应恢复        *)
(* 这些注释（见 README.md）。                                          *)
(***************************************************************************)
EXTENDS Naturals, FiniteSets

CONSTANTS
  \* @type: Set(Str);
  Plugins,
  \* @type: Set(Str);
  Slots,
  \* @type: Set(Str);
  Jobs,
  \* @type: Set(Int);
  Ops,
  \* @type: Int;
  MaxSessGen,
  \* @type: Int;
  MaxSlotGen,
  \* @type: Int;
  MaxEpoch,
  \* @type: Bool;
  DefectSkipSessionGate,
  \* @type: Bool;
  DefectSkipHandleGate,
  \* @type: Bool;
  DefectSkipEpochGate

SessGens == 1..MaxSessGen
SlotGens == 1..MaxSlotGen
Epochs == 0..MaxEpoch

\* none 的规范表示：空插件/0 代/空句柄（slot=""、gen=0、epoch=0）。
\* @type: {slot: Str, gen: Int, epoch: Int};
NoneHandle == [slot |-> "", gen |-> 0, epoch |-> 0]
\* @type: {p: Str, g: Int, h: {slot: Str, gen: Int, epoch: Int}};
NoneOwner == [p |-> "", g |-> 0, h |-> NoneHandle]

\* 具体有限纯提交函数：把操作标签加入领域状态（SPEC §2 的 commit 示例）。
\* @type: (Int, Set(Int)) => Set(Int);
Commit(op, m) == m \union {op}

(*--algorithm Composition
variables
  active = [p \in Plugins |-> 0];
  sessGen = [p \in Plugins |-> 0];
  live = [s \in Slots |-> FALSE];
  gen = [s \in Slots |-> 0];
  epoch = 0;
  jobState = [j \in Jobs |-> "idle"];
  jobOwner = [j \in Jobs |-> NoneOwner];
  mem = {};
  memRef = {};
  lastCommit = NoneOwner;
  lastCommitRef = NoneOwner;

begin
  Loop:
  while TRUE do
    either
      \* ---- Attach(p)：active[p]=0 时签发下一代并清 lastCommit ----------
      with p \in Plugins do
        if (active[p] = 0) /\ (sessGen[p] < MaxSessGen) then
          active[p] := sessGen[p] + 1;
          sessGen[p] := sessGen[p] + 1;
          lastCommit := NoneOwner;
          lastCommitRef := NoneOwner;
        else
          \* 已有活动会话（不覆盖）或达到 MaxSessGen：整个状态不变。
          skip;
        end if;
      end with;
    or
      \* ---- DetachSession(p,g)：只吊销当前活动代，不动 sessGen ----------
      with p \in Plugins, g \in SessGens do
        \* 内联 SessionActive(p,g)（pcal 把 Next 放在本位置，前向引用命名
        \* 谓词会被 SANY 拒绝；见 Handles.tla 的同样处理）。
        if (g > 0) /\ (active[p] = g) then
          active[p] := 0;
          lastCommit := NoneOwner;
          lastCommitRef := NoneOwner;
        else
          \* 旧代/错误代/重复/未 attach：整个状态不变。
          skip;
        end if;
      end with;
    or
      \* ---- Bind(s)：仅在空槽且 gen<MaxSlotGen 时绑定下一代 --------------
      with s \in Slots do
        if (live[s] = FALSE) /\ (gen[s] < MaxSlotGen) then
          gen[s] := gen[s] + 1;
          live[s] := TRUE;
          lastCommit := NoneOwner;
          lastCommitRef := NoneOwner;
        else
          \* 活槽再次 Bind 或 gen 耗尽：整个状态不变（不覆盖活动对象）。
          skip;
        end if;
      end with;
    or
      \* ---- DetachHandle(s,g)：仅 live 且当前 gen=g，保留 gen -----------
      with s \in Slots, g \in SlotGens do
        if live[s] /\ (gen[s] = g) then
          live[s] := FALSE;
          lastCommit := NoneOwner;
          lastCommitRef := NoneOwner;
        else
          \* 旧代/错误代/重复/空槽：整个状态不变（不杀新 Bind）。
          skip;
        end if;
      end with;
    or
      \* ---- NewEpoch()：成功 epoch+1 并清 lastCommit；达到界则 skip -----
      if epoch < MaxEpoch then
        epoch := epoch + 1;
        lastCommit := NoneOwner;
        lastCommitRef := NoneOwner;
      else
        skip;
      end if;
    or
      \* ---- Submit(p,g,s,hg,he,j)：活动会话 + 空闲任务 + 有效句柄 --------
      with p \in Plugins, g \in SessGens, s \in Slots, hg \in SlotGens, he \in Epochs, j \in Jobs do
        \* 内联 SessionActive(p,g) 与 ValidHandle([s,hg,he])；s/hg/he 都在
        \* 有限域内，故 ValidHandle 的域守卫自动成立。
        if (g > 0) /\ (active[p] = g)
           /\ (jobState[j] = "idle")
           /\ live[s] /\ (gen[s] = hg) /\ (hg > 0) /\ (he = epoch)
        then
          \* 记录任务归属，并在此刻捕获完整句柄 h=(s,hg,he)。
          jobState[j] := "pending";
          jobOwner[j] := [p |-> p, g |-> g, h |-> [slot |-> s, gen |-> hg, epoch |-> he]];
        else
          \* 旧会话/占用任务槽/无效句柄：整个状态不变。
          skip;
        end if;
      end with;
    or
      \* ---- Complete(j)：pending -> done，owner/h 保留，不改 mem ---------
      with j \in Jobs do
        if jobState[j] = "pending" then
          jobState[j] := "done";
        else
          \* idle/done（重复 Complete）：整个状态不变。
          skip;
        end if;
      end with;
    or
      \* ---- ReclaimDone(p,g,j)：仅 done 且 owner=(p,g,h)，不要求会话活动 --
      with p \in Plugins, g \in SessGens, j \in Jobs do
        if (jobState[j] = "done") /\ (jobOwner[j].p = p) /\ (jobOwner[j].g = g) then
          jobState[j] := "idle";
          jobOwner[j] := NoneOwner;
        else
          \* pending/idle/错误 owner：整个状态不变（不能清别的代的 done）。
          skip;
        end if;
      end with;
    or
      \* ---- TryCommit(p,g,j,op)：两道门禁 + done/owner；失败整状态恒等 ----
      with p \in Plugins, g \in SessGens, j \in Jobs, op \in Ops do
        \* 内联 SessionActive 与 HandleGate(owner[j].h)；句柄只从 owner[j]
        \* 捕获值读取，绝不从 slot/gen/epoch 的当前值重拼。
        if (DefectSkipSessionGate \/ ((g > 0) /\ (active[p] = g)))
           /\ (jobState[j] = "done")
           /\ (jobOwner[j].p = p)
           /\ (jobOwner[j].g = g)
           /\ ( DefectSkipHandleGate
                \/ ( /\ (jobOwner[j].h.slot \in Slots)
                     /\ live[jobOwner[j].h.slot]
                     /\ (gen[jobOwner[j].h.slot] = jobOwner[j].h.gen)
                     /\ (jobOwner[j].h.gen > 0)
                     /\ (DefectSkipEpochGate \/ (jobOwner[j].h.epoch = epoch)) ) )
        then
          \* 注意：完整有效性判断必须在任何赋值之前，因此这里先嵌套 if；
          \* 否则 PlusCal 的顺序语义会把 jobState[j]/jobOwner[j] 读成赋值后的
          \* 原语化值（jobState'=idle 使条件永假）。下面两个分支共享同样的
          \* 实际状态更新；只有完整 SPEC 三条件成立的分支才同步参考量。
          \* 内联完整 ValidHandle(owner[j].h) 与 SessionActive(p,g)。
          if (g > 0) /\ (active[p] = g)
             /\ (jobState[j] = "done")
             /\ (jobOwner[j].p = p)
             /\ (jobOwner[j].g = g)
             /\ (jobOwner[j].h.slot \in Slots)
             /\ live[jobOwner[j].h.slot]
             /\ (gen[jobOwner[j].h.slot] = jobOwner[j].h.gen)
             /\ (jobOwner[j].h.gen > 0)
             /\ (jobOwner[j].h.epoch = epoch)
          then
            \* 使用 owner[j] 捕获的句柄（ValidHandle 只读它）。
            mem := Commit(op, mem);
            memRef := Commit(op, memRef);
            lastCommit := jobOwner[j];
            lastCommitRef := jobOwner[j];
            jobState[j] := "idle";
            jobOwner[j] := NoneOwner;
          else
            \* 缺陷分支：只改实际状态，参考量 memRef/lastCommitRef 不变，
            \* 以便 Safety 的参考等式（C7）与 C4 反证。
            mem := Commit(op, mem);
            lastCommit := jobOwner[j];
            jobState[j] := "idle";
            jobOwner[j] := NoneOwner;
          end if;
        else
          \* 任一门禁/任务条件不满足：整个状态不变（不消费任务、不写 mem）。
          skip;
        end if;
      end with;
    end either;
  end while;
end algorithm; *)

\* BEGIN TRANSLATION
VARIABLES
  \* @type: Str -> Int;
  active,
  \* @type: Str -> Int;
  sessGen,
  \* @type: Str -> Bool;
  live,
  \* @type: Str -> Int;
  gen,
  \* @type: Int;
  epoch,
  \* @type: Str -> Str;
  jobState,
  \* @type: Str -> {p: Str, g: Int, h: {slot: Str, gen: Int, epoch: Int}};
  jobOwner,
  \* @type: Set(Int);
  mem,
  \* @type: Set(Int);
  memRef,
  \* @type: {p: Str, g: Int, h: {slot: Str, gen: Int, epoch: Int}};
  lastCommit,
  \* @type: {p: Str, g: Int, h: {slot: Str, gen: Int, epoch: Int}};
  lastCommitRef

vars == << active, sessGen, live, gen, epoch, jobState, jobOwner, mem, memRef,
           lastCommit, lastCommitRef >>

Init == (* Global variables *)
        /\ active = [p \in Plugins |-> 0]
        /\ sessGen = [p \in Plugins |-> 0]
        /\ live = [s \in Slots |-> FALSE]
        /\ gen = [s \in Slots |-> 0]
        /\ epoch = 0
        /\ jobState = [j \in Jobs |-> "idle"]
        /\ jobOwner = [j \in Jobs |-> NoneOwner]
        /\ mem = {}
        /\ memRef = {}
        /\ lastCommit = NoneOwner
        /\ lastCommitRef = NoneOwner

Next == \/ /\ \E p \in Plugins:
                IF (active[p] = 0) /\ (sessGen[p] < MaxSessGen)
                   THEN /\ active' = [active EXCEPT ![p] = sessGen[p] + 1]
                        /\ sessGen' = [sessGen EXCEPT ![p] = sessGen[p] + 1]
                        /\ lastCommit' = NoneOwner
                        /\ lastCommitRef' = NoneOwner
                   ELSE /\ TRUE
                        /\ UNCHANGED << active, sessGen, lastCommit,
                                        lastCommitRef >>
           /\ UNCHANGED <<live, gen, epoch, jobState, jobOwner, mem, memRef>>
        \/ /\ \E p \in Plugins:
                \E g \in SessGens:
                  IF (g > 0) /\ (active[p] = g)
                     THEN /\ active' = [active EXCEPT ![p] = 0]
                          /\ lastCommit' = NoneOwner
                          /\ lastCommitRef' = NoneOwner
                     ELSE /\ TRUE
                          /\ UNCHANGED << active, lastCommit, lastCommitRef >>
           /\ UNCHANGED <<sessGen, live, gen, epoch, jobState, jobOwner, mem, memRef>>
        \/ /\ \E s \in Slots:
                IF (live[s] = FALSE) /\ (gen[s] < MaxSlotGen)
                   THEN /\ gen' = [gen EXCEPT ![s] = gen[s] + 1]
                        /\ live' = [live EXCEPT ![s] = TRUE]
                        /\ lastCommit' = NoneOwner
                        /\ lastCommitRef' = NoneOwner
                   ELSE /\ TRUE
                        /\ UNCHANGED << live, gen, lastCommit,
                                        lastCommitRef >>
           /\ UNCHANGED <<active, sessGen, epoch, jobState, jobOwner, mem, memRef>>
        \/ /\ \E s \in Slots:
                \E g \in SlotGens:
                  IF live[s] /\ (gen[s] = g)
                     THEN /\ live' = [live EXCEPT ![s] = FALSE]
                          /\ lastCommit' = NoneOwner
                          /\ lastCommitRef' = NoneOwner
                     ELSE /\ TRUE
                          /\ UNCHANGED << live, lastCommit, lastCommitRef >>
           /\ UNCHANGED <<active, sessGen, gen, epoch, jobState, jobOwner, mem, memRef>>
        \/ /\ IF epoch < MaxEpoch
                 THEN /\ epoch' = epoch + 1
                      /\ lastCommit' = NoneOwner
                      /\ lastCommitRef' = NoneOwner
                 ELSE /\ TRUE
                      /\ UNCHANGED << epoch, lastCommit, lastCommitRef >>
           /\ UNCHANGED <<active, sessGen, live, gen, jobState, jobOwner, mem, memRef>>
        \/ /\ \E p \in Plugins:
                \E g \in SessGens:
                  \E s \in Slots:
                    \E hg \in SlotGens:
                      \E he \in Epochs:
                        \E j \in Jobs:
                          IF (g > 0) /\ (active[p] = g)
                             /\ (jobState[j] = "idle")
                             /\ live[s] /\ (gen[s] = hg) /\ (hg > 0) /\ (he = epoch)
                             THEN /\ jobState' = [jobState EXCEPT ![j] = "pending"]
                                  /\ jobOwner' = [jobOwner EXCEPT ![j] = [p |-> p, g |-> g, h |-> [slot |-> s, gen |-> hg, epoch |-> he]]]
                             ELSE /\ TRUE
                                  /\ UNCHANGED << jobState, jobOwner >>
           /\ UNCHANGED <<active, sessGen, live, gen, epoch, mem, memRef, lastCommit, lastCommitRef>>
        \/ /\ \E j \in Jobs:
                IF jobState[j] = "pending"
                   THEN /\ jobState' = [jobState EXCEPT ![j] = "done"]
                   ELSE /\ TRUE
                        /\ UNCHANGED jobState
           /\ UNCHANGED <<active, sessGen, live, gen, epoch, jobOwner, mem, memRef, lastCommit, lastCommitRef>>
        \/ /\ \E p \in Plugins:
                \E g \in SessGens:
                  \E j \in Jobs:
                    IF (jobState[j] = "done") /\ (jobOwner[j].p = p) /\ (jobOwner[j].g = g)
                       THEN /\ jobState' = [jobState EXCEPT ![j] = "idle"]
                            /\ jobOwner' = [jobOwner EXCEPT ![j] = NoneOwner]
                       ELSE /\ TRUE
                            /\ UNCHANGED << jobState, jobOwner >>
           /\ UNCHANGED <<active, sessGen, live, gen, epoch, mem, memRef, lastCommit, lastCommitRef>>
        \/ /\ \E p \in Plugins:
                \E g \in SessGens:
                  \E j \in Jobs:
                    \E op \in Ops:
                      IF (DefectSkipSessionGate \/ ((g > 0) /\ (active[p] = g)))
                         /\ (jobState[j] = "done")
                         /\ (jobOwner[j].p = p)
                         /\ (jobOwner[j].g = g)
                         /\ ( DefectSkipHandleGate
                              \/ ( /\ (jobOwner[j].h.slot \in Slots)
                                   /\ live[jobOwner[j].h.slot]
                                   /\ (gen[jobOwner[j].h.slot] = jobOwner[j].h.gen)
                                   /\ (jobOwner[j].h.gen > 0)
                                   /\ (DefectSkipEpochGate \/ (jobOwner[j].h.epoch = epoch)) ) )
                         THEN /\ IF (g > 0) /\ (active[p] = g)
                                    /\ (jobState[j] = "done")
                                    /\ (jobOwner[j].p = p)
                                    /\ (jobOwner[j].g = g)
                                    /\ (jobOwner[j].h.slot \in Slots)
                                    /\ live[jobOwner[j].h.slot]
                                    /\ (gen[jobOwner[j].h.slot] = jobOwner[j].h.gen)
                                    /\ (jobOwner[j].h.gen > 0)
                                    /\ (jobOwner[j].h.epoch = epoch)
                                    THEN /\ mem' = Commit(op, mem)
                                         /\ memRef' = Commit(op, memRef)
                                         /\ lastCommit' = jobOwner[j]
                                         /\ lastCommitRef' = jobOwner[j]
                                         /\ jobState' = [jobState EXCEPT ![j] = "idle"]
                                         /\ jobOwner' = [jobOwner EXCEPT ![j] = NoneOwner]
                                    ELSE /\ mem' = Commit(op, mem)
                                         /\ lastCommit' = jobOwner[j]
                                         /\ jobState' = [jobState EXCEPT ![j] = "idle"]
                                         /\ jobOwner' = [jobOwner EXCEPT ![j] = NoneOwner]
                                         /\ UNCHANGED << memRef,
                                                         lastCommitRef >>
                         ELSE /\ TRUE
                              /\ UNCHANGED << jobState, jobOwner, mem,
                                              memRef, lastCommit,
                                              lastCommitRef >>
           /\ UNCHANGED <<active, sessGen, live, gen, epoch>>

Spec == Init /\ [][Next]_vars

\* END TRANSLATION

(***************************************************************************)
(* 有效谓词（SPEC §2）：                                                    *)
(*   SessionActive(p,g) ⇔ p∈Plugins ∧ g>0 ∧ active[p]=g                     *)
(*   ValidHandle(h)     ⇔ h.slot∈Slots ∧ live[h.slot] ∧ gen[h.slot]=h.gen  *)
(*                        ∧ h.gen>0 ∧ h.epoch=epoch                         *)
(* 句柄 record 的 slot 域守卫使谓词对 NoneHandle 也是全定义的。             *)
(***************************************************************************)
\* @type: (Str, Int) => Bool;
SessionActive(p, g) ==
  /\ p \in Plugins
  /\ g > 0
  /\ active[p] = g

\* @type: {slot: Str, gen: Int, epoch: Int} => Bool;
ValidHandle(h) ==
  /\ h.slot \in Slots
  /\ (IF h.slot \in Slots THEN live[h.slot] ELSE FALSE)
  /\ (IF h.slot \in Slots THEN gen[h.slot] = h.gen ELSE FALSE)
  /\ h.gen > 0
  /\ h.epoch = epoch

\* TryCommit 句柄门禁（含缺陷开关）：
\*   DefectSkipHandleGate=TRUE → 整项句柄检查被跳过；
\*   DefectSkipEpochGate =TRUE → 只跳过 epoch 相等项，保留 live/gen/g>0；
\*   全部 FALSE → 与 ValidHandle 等价。
\* @type: {slot: Str, gen: Int, epoch: Int} => Bool;
HandleGate(h) ==
  DefectSkipHandleGate
  \/ ( /\ h.slot \in Slots
       /\ live[h.slot]
       /\ (gen[h.slot] = h.gen)
       /\ (h.gen > 0)
       /\ (DefectSkipEpochGate \/ (h.epoch = epoch)) )

(***************************************************************************)
(* 安全不变量（SPEC §4 C1–C4、C7 的可观察状态后果）。                      *)
(***************************************************************************)

\* 基本范围：会话/句柄/epoch/owner/mem/lastCommit 都在有限域内。
StateRanges ==
  /\ \A p \in Plugins : sessGen[p] \in 0..MaxSessGen
  /\ \A p \in Plugins : active[p] \in 0..MaxSessGen
  /\ \A s \in Slots : gen[s] \in 0..MaxSlotGen
  /\ epoch \in Epochs
  /\ \A j \in Jobs : jobState[j] \in {"idle", "pending", "done"}
  /\ \A j \in Jobs : jobOwner[j].p \in Plugins \cup {""}
  /\ \A j \in Jobs : jobOwner[j].g \in 0..MaxSessGen
  /\ \A j \in Jobs : jobOwner[j].h.slot \in Slots \cup {""}
  /\ \A j \in Jobs : jobOwner[j].h.gen \in 0..MaxSlotGen
  /\ \A j \in Jobs : jobOwner[j].h.epoch \in Epochs
  /\ mem \subseteq Ops
  /\ memRef \subseteq Ops
  /\ (lastCommit = NoneOwner)
     \/ ( /\ lastCommit.p \in Plugins
          /\ lastCommit.g \in 0..MaxSessGen
          /\ lastCommit.h.slot \in Slots
          /\ lastCommit.h.gen \in 0..MaxSlotGen
          /\ lastCommit.h.epoch \in Epochs )

\* C1 SessionAccounting：active[p]∈{0,sessGen[p]}，active 不指向未签发代。
\* （“Attach 成功时 sessGen 严格 +1、其余动作不动 sessGen”由动作体编码；
\*   active 是函数，故每个插件至多一个活动会话代。）
C1_SessionAccounting ==
  /\ \A p \in Plugins : (active[p] = 0) \/ (active[p] = sessGen[p])
  /\ \A p \in Plugins : active[p] <= sessGen[p]

\* C2 HandleAccounting：live⇒gen>0；每个 live 槽的当前句柄 HandleOf(s) 有效；
\* gen/epoch 的范围/单调/永久性由动作体与 ValidHandle 的等值条件给出（见头注）。
C2_HandleAccounting ==
  /\ \A s \in Slots : live[s] => (gen[s] > 0)
  /\ \A s \in Slots : live[s] => ValidHandle([slot |-> s, gen |-> gen[s], epoch |-> epoch])
  /\ \A s \in Slots : gen[s] <= MaxSlotGen

\* owner 记录的形状：NoneOwner，或 (p,g,h) 且 g>0、g≤sessGen[p]、
\* h=(s,hg,he) 且 hg∈1..gen[s]、he≤epoch（提交时捕获的句柄不高于当前高水位）。
\* @type: {p: Str, g: Int, h: {slot: Str, gen: Int, epoch: Int}} => Bool;
JobOwnerWellFormed(o) ==
  (o = NoneOwner)
  \/ ( /\ o.p \in Plugins
       /\ o.g \in SessGens
       /\ o.g <= sessGen[o.p]
       /\ o.h.slot \in Slots
       /\ o.h.gen \in SlotGens
       /\ o.h.gen <= gen[o.h.slot]
       /\ o.h.epoch \in Epochs
       /\ o.h.epoch <= epoch )

\* C3 JobAccounting：idle ⇔ owner=NoneOwner；非 idle owner 形状正确且属于
\* 已签发的会话代/句柄高水位（不别名、不伪造）。
C3_JobAccounting ==
  /\ \A j \in Jobs : (jobState[j] = "idle") <=> (jobOwner[j] = NoneOwner)
  /\ \A j \in Jobs : JobOwnerWellFormed(jobOwner[j])

\* C4 CommitSound / BothGates：lastCommit 为 none，或当前同时满足活动会话
\* 门禁与有效句柄门禁（因此不可能出现旧会话/旧 gen/旧 epoch 的提交记录）。
C4_LastCommitSound ==
  (lastCommit = NoneOwner)
  \/ ( /\ lastCommit.p \in Plugins
       /\ SessionActive(lastCommit.p, lastCommit.g)
       /\ ValidHandle(lastCommit.h) )

\* C5–C7 的参考见证：mem 只按完整门禁提交更新；lastCommit 只由完整门禁的
\* TryCommit 设置并只由成功生命周期迁移清空；从未提交时 mem={} 且
\* lastCommit=none。Submit/Complete/ReclaimDone 对 mem/lastCommit/Ref 都
\* 无赋值（由动作体直接编码并由 TLC 穷尽检查）。
C7_NoBackdoorCommit ==
  /\ mem = memRef
  /\ lastCommit = lastCommitRef
  /\ ((mem = {}) => (lastCommit = NoneOwner))

Safety ==
  /\ StateRanges
  /\ C1_SessionAccounting
  /\ C2_HandleAccounting
  /\ C3_JobAccounting
  /\ C4_LastCommitSound
  /\ C7_NoBackdoorCommit

\* Apalache 专用等价包装：与 Safety 语义相同，但只生成 1 个 VC
\* （避免 Apalache 把顶层合取拆成多个 VC 逐状态查询）。TLC 直接检查 Safety。
ApalacheSafety == (Safety <=> TRUE)

(***************************************************************************)
(* 非空真/合法成功提交可达（SPEC §4 C5）：SuccessWitness 只由合法路径可达： *)
(* Attach→Bind→Submit→Complete→TryCommit 后 mem 非空、lastCommit 为当前      *)
(* 活动会话下的有效句柄三元组、参考量相等、全部任务已消费回 idle。          *)
(* 单独的 reach_*.cfg 检查 `INVARIANT SuccessUnreachable == ~SuccessWitness` *)
(* 并以反例形式得到可达轨迹（见 RESULTS.md；不是活性/不是 Safety 的一部分）。*)
(***************************************************************************)
SuccessWitness ==
  /\ mem /= {}
  /\ mem = memRef
  /\ lastCommit /= NoneOwner
  /\ lastCommit = lastCommitRef
  /\ SessionActive(lastCommit.p, lastCommit.g)
  /\ ValidHandle(lastCommit.h)
  /\ \A j \in Jobs : jobState[j] = "idle"

SuccessUnreachable == ~SuccessWitness

(***************************************************************************)
(* 定向诊断不变量（不在 Safety 中；正确配置下均由 C4 蕴含，因此恒真）。     *)
(* 它们只在对应缺陷配置上被证伪，用来取得具体“旧会话仍在但代次已被超越”/   *)
(* “旧 gen 但槽仍 live”/“句柄已 dead”/“旧 epoch 但 live/gen 匹配”的反例。 *)
(***************************************************************************)

\* 已被新一代取代但仍 active!=0 的会话提交记录（旧会话且新代活动）。
NoSupersededSessionLastCommit ==
  \/ lastCommit = NoneOwner
  \/ ~( /\ lastCommit.p \in Plugins
        /\ active[lastCommit.p] > 0
        /\ active[lastCommit.p] /= lastCommit.g )

\* lastCommit 的句柄 gen 低于当前 live 槽的 gen（旧 gen 重新 Bind 后的写入）。
NoStaleGenLastCommit ==
  \/ lastCommit = NoneOwner
  \/ ~( /\ lastCommit.h.slot \in Slots
        /\ live[lastCommit.h.slot]
        /\ gen[lastCommit.h.slot] > lastCommit.h.gen )

\* lastCommit 的句柄 slot 已不 live（dead handle 写入）。
NoDeadHandleLastCommit ==
  \/ lastCommit = NoneOwner
  \/ ~( /\ lastCommit.h.slot \in Slots
        /\ ~live[lastCommit.h.slot] )

\* lastCommit 的句柄 live 且 gen 仍匹配，但 epoch 早于当前 epoch（旧回合写入）。
NoOldEpochLastCommit ==
  \/ lastCommit = NoneOwner
  \/ ~( /\ lastCommit.h.slot \in Slots
        /\ live[lastCommit.h.slot]
        /\ gen[lastCommit.h.slot] = lastCommit.h.gen
        /\ lastCommit.h.epoch < epoch )

============================================================================
