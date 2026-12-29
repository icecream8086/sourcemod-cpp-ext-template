---------------------------- MODULE HotReload ----------------------------
(***************************************************************************)
(* 插件热重载会话核心协议的形式模型（PlusCal -> TLA+）。                    *)
(* 规格来源：formal/hot-reload/SPEC.md（下称 SPEC）。                       *)
(* 工具：pcal.trans 1.11（翻译）；TLC 2.19（显式状态穷尽）；                *)
(*       Apalache 0.63.0（有界符号检查，长度界见 RESULTS.md）。             *)
(*                                                                         *)
(* 范围与抽象（对应 SPEC §2–§6）：                                          *)
(*   - 所有操作由主线程串行执行。模型只有一个 PlusCal 进程，通过 `either`   *)
(*     在任意一步选择一个操作（含任意 token/参数），因此覆盖全部有限交错；  *)
(*     Complete 是 worker 完成事件在主线程安全点的调用，可与任意已发生的   *)
(*     操作交错。不额外假设公平性（生成的 Spec 无 fairness，cfg 用 INIT/  *)
(*     NEXT/INVARIANT）。                                                   *)
(*   - 有限实例常量：Plugins / Slots / Jobs / JobPlugin / MaxGen / Ops。     *)
(*     本模型把 jobPlugin[j] 定义为 j（cfg 取 Jobs = {p1,p2}，即每个任务  *)
(*     归属同名插件；两个插件各有一个任务槽）。代数 Gens = 1..MaxGen。      *)
(*   - 代次是有界 Nat（1..MaxGen）；达到 MaxGen 后 Attach 是无效调用。SPEC *)
(*     的任意 Nat 生成在有限模型中按 MaxGen 截断；安全性检查针对该有界实例。*)
(*     模型不证明活性：pending 可永远不完成，进程无限循环。                 *)
(*   - 域状态 sigma[p] 抽象为记录 [gen |-> g, op |-> op]：commit(p,g,op)   *)
(*     原子覆盖为提交代 g 与操作标签 op；只用来观察迟到/错误提交是否真的   *)
(*     改写了领域状态。sigma 在 Detach 后保留（SPEC 未要求清空域状态）。    *)
(*                                                                         *)
(* 变量（SPEC §2）：                                                        *)
(*   active[p]      当前活动会话代，0 = 无                                  *)
(*   lastGen[p]     已签发最大代（只由 Attach 递增）                        *)
(*   lastWriter[p]  幽灵量：最后一次成功提交的代，Attach/Detach 清 0        *)
(*   draining[p]    处于 Draining 的会话代集合（无写/注册权限）             *)
(*   dead[p]        处于 Dead 的会话代集合（只留代数记录）                  *)
(*   owner[p][s]    资源槽当前 owner 代（0 = 空）                           *)
(*   jobOwner[j]    任务目标代（0 = 无）                                    *)
(*   jobState[j]    "idle" | "pending" | "done"                             *)
(*   sigma[p]       域持久状态抽象 [gen |-> Nat, op |-> Nat]                *)
(*   issued[p]      幽灵量：曾经签发过的代集合（仅 Attach 成功时加入）      *)
(*   shadowOwner[p][s] 幽灵/参考资源归属表：只按 SPEC 的有效 Register /      *)
(*                  Unregister / Active-Detach 规则更新；用来检查“无效/旧代 *)
(*                  调用绝不改变归属”以及“新代资源不被旧代清掉”。           *)
(*                                                                         *)
(* 无效调用（SPEC §2 末、§4 I9）：本模型让每个操作的每种参数组合始终可执行。*)
(* 前置条件不满足时走显式 `else skip` 分支（所有变量不变），所以迟到/重复/ *)
(* 错代/未完成等尝试都是可观察的中性步，而不是靠守卫简单隐藏。              *)
(*                                                                         *)
(* 缺陷注入（全部默认 FALSE；正确配置 cfg 显式置 FALSE）：                  *)
(*   DefectStaleApply      Apply 跳过 Active(p)=g 检查；jobOwner/done/插件  *)
(*                         匹配仍检查。旧代 done 任务可被旧 token 提交。      *)
(*   DefectUnregisterGuard Unregister 跳过 Active(p)=g 与 owner[p][s]=g     *)
(*                         检查：只要槽非空，任意 token（含旧代）都清槽。    *)
(*   DefectStaleDetach     对非活动的已签发旧代（迟到/重复 Detach）跳过归属 *)
(*                         检查，直接清空该插件全部资源槽。                 *)
(* 缺陷分支只破坏实际的 owner / sigma / lastWriter， 不改写参考 shadowOwner *)
(* 或 issued；因此违反不变量时轨迹里能直接看到实际表与参考表的差异。        *)
(*                                                                         *)
(* PlusCal 源码在下；其后的 BEGIN/END TRANSLATION 注释标记之间由          *)
(* pcal.trans 生成（为避免干扰 pcal 定位，此处不写标记原文）。Apalache 需要 *)
(* 在 VARIABLES 前需要 `@type` 注释；重新翻译后应恢复（见 README.md）。  *)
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
  MaxGen,
  \* @type: Bool;
  AllowOverlap,
  \* @type: Bool;
  DefectStaleApply,
  \* @type: Bool;
  DefectUnregisterGuard,
  \* @type: Bool;
  DefectStaleDetach

Gens == 1..MaxGen

\* 本实例中 jobPlugin[j] = j：任务 id 与所属插件 id 同名（cfg: Jobs = {p1,p2}）。
JobPlugin == [j \in Jobs |-> j]

(*--algorithm HotReload
variables
  active = [p \in Plugins |-> 0];
  lastGen = [p \in Plugins |-> 0];
  lastWriter = [p \in Plugins |-> 0];
  draining = [p \in Plugins |-> {}];
  dead = [p \in Plugins |-> {}];
  issued = [p \in Plugins |-> {}];
  owner = [p \in Plugins |-> [s \in Slots |-> 0]];
  shadowOwner = [p \in Plugins |-> [s \in Slots |-> 0]];
  jobOwner = [j \in Jobs |-> 0];
  jobState = [j \in Jobs |-> "idle"];
  sigma = [p \in Plugins |-> [gen |-> 0, op |-> 0]];

begin
  Loop:
  while TRUE do
    either
      \* ---- SPEC §3.1 Attach(p)：挂新代会话 --------------------------------
      with p \in Plugins do
        if (active[p] = 0) /\ (lastGen[p] < MaxGen)
           /\ (AllowOverlap \/ draining[p] = {})
        then
          \* g' = lastGen[p] + 1；签发后代次严格增大；清旧 lastWriter。
          active[p] := lastGen[p] + 1;
          lastGen[p] := lastGen[p] + 1;
          lastWriter[p] := 0;
          issued[p] := issued[p] \union {lastGen[p]};
        else
          skip;
        end if;
      end with;
    or
      \* ---- SPEC §3.2 Detach(p,g)：冻结并撤销旧会话 ------------------------
      with p \in Plugins, g \in Gens do
        if active[p] = g then
          active[p] := 0;
          lastWriter[p] := 0;
          \* 只清 owner == g 的槽；其他代的槽必须保留。
          owner[p] := [s \in Slots |-> IF owner[p][s] = g THEN 0 ELSE owner[p][s]];
          shadowOwner[p] := [s \in Slots |-> IF shadowOwner[p][s] = g THEN 0 ELSE shadowOwner[p][s]];
          draining[p] := draining[p] \union {g};
          \* 任务记录 jobOwner/jobState 保留，允许迟到 Complete；sigma 保留。
        elsif DefectStaleDetach /\ (g \in issued[p]) then
          \* DEFECT：跳过 token 归属检查；迟到/重复旧代 Detach 清空全部槽，
          \* 从而误删新代已注册的资源。参考表 shadowOwner 不变。
          owner[p] := [s \in Slots |-> 0];
        else
          skip;
        end if;
      end with;
    or
      \* ---- SPEC §3.3 FinishDrain(p,g)：仅 Draining -> Dead -----------------
      with p \in Plugins, g \in Gens do
        if g \in draining[p] then
          draining[p] := draining[p] \ {g};
          dead[p] := dead[p] \union {g};
        else
          skip;
        end if;
      end with;
    or
      \* ---- SPEC §3.4 Register(p,g,s) --------------------------------------
      with p \in Plugins, g \in Gens, s \in Slots do
        if (active[p] = g) /\ (owner[p][s] = 0) then
          owner[p][s] := g;
          shadowOwner[p][s] := g;
        else
          skip;
        end if;
      end with;
    or
      \* ---- SPEC §3.4 Unregister(p,g,s) ------------------------------------
      with p \in Plugins, g \in Gens, s \in Slots do
        if (active[p] = g) /\ (owner[p][s] = g) then
          owner[p][s] := 0;
          shadowOwner[p][s] := 0;
        elsif DefectUnregisterGuard /\ (owner[p][s] /= 0) then
          \* DEFECT：跳过 Active(p)=g 与 owner[p][s]=g 检查；任何非空槽都被
          \* 当前调用的（可能是旧代）token 清空；参考表不变。
          owner[p][s] := 0;
        else
          skip;
        end if;
      end with;
    or
      \* ---- SPEC §3.5 Submit(p,g,j) ----------------------------------------
      with p \in Plugins, g \in Gens, j \in Jobs do
        if (active[p] = g) /\ (JobPlugin[j] = p) /\ (jobState[j] = "idle") then
          jobOwner[j] := g;
          jobState[j] := "pending";
        else
          skip;
        end if;
      end with;
    or
      \* ---- SPEC §3.5 Complete(j)：worker 完成事件，只 pending -> done -----
      with j \in Jobs do
        if jobState[j] = "pending" then
          jobState[j] := "done";
          \* 保留 jobOwner[j]；不改 sigma / owner / lastWriter。
        else
          skip;
        end if;
      end with;
    or
      \* ---- SPEC §3.5 Apply(p,g,j,op)：提交 done 任务 ----------------------
      with p \in Plugins, g \in Gens, j \in Jobs, op \in Ops do
        if (JobPlugin[j] = p) /\ (jobOwner[j] = g) /\ (jobState[j] = "done")
           /\ (DefectStaleApply \/ (active[p] = g))
        then
          \* 原子提交：commit(op) 到 sigma；lastWriter := g；任务回到 idle。
          sigma[p] := [gen |-> g, op |-> op];
          lastWriter[p] := g;
          jobOwner[j] := 0;
          jobState[j] := "idle";
        else
          skip;
        end if;
      end with;
    or
      \* ---- SPEC §3.5 ReclaimDone(p,g,j)：回收 done 任务 --------------------
      \* 不要求 g 仍 Active；旧代 done 记录可被回收，但不能消费 pending/其他代
      \* 任务，也不改 sigma。
      with p \in Plugins, g \in Gens, j \in Jobs do
        if (JobPlugin[j] = p) /\ (jobOwner[j] = g) /\ (jobState[j] = "done") then
          jobOwner[j] := 0;
          jobState[j] := "idle";
        else
          skip;
        end if;
      end with;
    or
      \* ---- SPEC §3.6 TryWrite(p,g,op)：同步写入 ---------------------------
      with p \in Plugins, g \in Gens, op \in Ops do
        if active[p] = g then
          sigma[p] := [gen |-> g, op |-> op];
          lastWriter[p] := g;
        else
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
  lastGen,
  \* @type: Str -> Int;
  lastWriter,
  \* @type: Str -> Set(Int);
  draining,
  \* @type: Str -> Set(Int);
  dead,
  \* @type: Str -> Set(Int);
  issued,
  \* @type: Str -> Str -> Int;
  owner,
  \* @type: Str -> Str -> Int;
  shadowOwner,
  \* @type: Str -> Int;
  jobOwner,
  \* @type: Str -> Str;
  jobState,
  \* @type: Str -> {gen: Int, op: Int};
  sigma

vars == << active, lastGen, lastWriter, draining, dead, issued, owner,
           shadowOwner, jobOwner, jobState, sigma >>

Init == (* Global variables *)
        /\ active = [p \in Plugins |-> 0]
        /\ lastGen = [p \in Plugins |-> 0]
        /\ lastWriter = [p \in Plugins |-> 0]
        /\ draining = [p \in Plugins |-> {}]
        /\ dead = [p \in Plugins |-> {}]
        /\ issued = [p \in Plugins |-> {}]
        /\ owner = [p \in Plugins |-> [s \in Slots |-> 0]]
        /\ shadowOwner = [p \in Plugins |-> [s \in Slots |-> 0]]
        /\ jobOwner = [j \in Jobs |-> 0]
        /\ jobState = [j \in Jobs |-> "idle"]
        /\ sigma = [p \in Plugins |-> [gen |-> 0, op |-> 0]]

Next == \/ /\ \E p \in Plugins:
                IF (active[p] = 0) /\ (lastGen[p] < MaxGen)
                   /\ (AllowOverlap \/ draining[p] = {})
                   THEN /\ active' = [active EXCEPT ![p] = lastGen[p] + 1]
                        /\ lastGen' = [lastGen EXCEPT ![p] = lastGen[p] + 1]
                        /\ lastWriter' = [lastWriter EXCEPT ![p] = 0]
                        /\ issued' = [issued EXCEPT ![p] = issued[p] \union {lastGen'[p]}]
                   ELSE /\ TRUE
                        /\ UNCHANGED << active, lastGen, lastWriter, issued >>
           /\ UNCHANGED <<draining, dead, owner, shadowOwner, jobOwner, jobState, sigma>>
        \/ /\ \E p \in Plugins:
                \E g \in Gens:
                  IF active[p] = g
                     THEN /\ active' = [active EXCEPT ![p] = 0]
                          /\ lastWriter' = [lastWriter EXCEPT ![p] = 0]
                          /\ owner' = [owner EXCEPT ![p] = [s \in Slots |-> IF owner[p][s] = g THEN 0 ELSE owner[p][s]]]
                          /\ shadowOwner' = [shadowOwner EXCEPT ![p] = [s \in Slots |-> IF shadowOwner[p][s] = g THEN 0 ELSE shadowOwner[p][s]]]
                          /\ draining' = [draining EXCEPT ![p] = draining[p] \union {g}]
                     ELSE /\ IF DefectStaleDetach /\ (g \in issued[p])
                                THEN /\ owner' = [owner EXCEPT ![p] = [s \in Slots |-> 0]]
                                ELSE /\ TRUE
                                     /\ owner' = owner
                          /\ UNCHANGED << active, lastWriter, draining,
                                          shadowOwner >>
           /\ UNCHANGED <<lastGen, dead, issued, jobOwner, jobState, sigma>>
        \/ /\ \E p \in Plugins:
                \E g \in Gens:
                  IF g \in draining[p]
                     THEN /\ draining' = [draining EXCEPT ![p] = draining[p] \ {g}]
                          /\ dead' = [dead EXCEPT ![p] = dead[p] \union {g}]
                     ELSE /\ TRUE
                          /\ UNCHANGED << draining, dead >>
           /\ UNCHANGED <<active, lastGen, lastWriter, issued, owner, shadowOwner, jobOwner, jobState, sigma>>
        \/ /\ \E p \in Plugins:
                \E g \in Gens:
                  \E s \in Slots:
                    IF (active[p] = g) /\ (owner[p][s] = 0)
                       THEN /\ owner' = [owner EXCEPT ![p][s] = g]
                            /\ shadowOwner' = [shadowOwner EXCEPT ![p][s] = g]
                       ELSE /\ TRUE
                            /\ UNCHANGED << owner, shadowOwner >>
           /\ UNCHANGED <<active, lastGen, lastWriter, draining, dead, issued, jobOwner, jobState, sigma>>
        \/ /\ \E p \in Plugins:
                \E g \in Gens:
                  \E s \in Slots:
                    IF (active[p] = g) /\ (owner[p][s] = g)
                       THEN /\ owner' = [owner EXCEPT ![p][s] = 0]
                            /\ shadowOwner' = [shadowOwner EXCEPT ![p][s] = 0]
                       ELSE /\ IF DefectUnregisterGuard /\ (owner[p][s] /= 0)
                                  THEN /\ owner' = [owner EXCEPT ![p][s] = 0]
                                  ELSE /\ TRUE
                                       /\ owner' = owner
                            /\ UNCHANGED shadowOwner
           /\ UNCHANGED <<active, lastGen, lastWriter, draining, dead, issued, jobOwner, jobState, sigma>>
        \/ /\ \E p \in Plugins:
                \E g \in Gens:
                  \E j \in Jobs:
                    IF (active[p] = g) /\ (JobPlugin[j] = p) /\ (jobState[j] = "idle")
                       THEN /\ jobOwner' = [jobOwner EXCEPT ![j] = g]
                            /\ jobState' = [jobState EXCEPT ![j] = "pending"]
                       ELSE /\ TRUE
                            /\ UNCHANGED << jobOwner, jobState >>
           /\ UNCHANGED <<active, lastGen, lastWriter, draining, dead, issued, owner, shadowOwner, sigma>>
        \/ /\ \E j \in Jobs:
                IF jobState[j] = "pending"
                   THEN /\ jobState' = [jobState EXCEPT ![j] = "done"]
                   ELSE /\ TRUE
                        /\ UNCHANGED jobState
           /\ UNCHANGED <<active, lastGen, lastWriter, draining, dead, issued, owner, shadowOwner, jobOwner, sigma>>
        \/ /\ \E p \in Plugins:
                \E g \in Gens:
                  \E j \in Jobs:
                    \E op \in Ops:
                      IF (JobPlugin[j] = p) /\ (jobOwner[j] = g) /\ (jobState[j] = "done")
                         /\ (DefectStaleApply \/ (active[p] = g))
                         THEN /\ sigma' = [sigma EXCEPT ![p] = [gen |-> g, op |-> op]]
                              /\ lastWriter' = [lastWriter EXCEPT ![p] = g]
                              /\ jobOwner' = [jobOwner EXCEPT ![j] = 0]
                              /\ jobState' = [jobState EXCEPT ![j] = "idle"]
                         ELSE /\ TRUE
                              /\ UNCHANGED << lastWriter, jobOwner,
                                              jobState, sigma >>
           /\ UNCHANGED <<active, lastGen, draining, dead, issued, owner, shadowOwner>>
        \/ /\ \E p \in Plugins:
                \E g \in Gens:
                  \E j \in Jobs:
                    IF (JobPlugin[j] = p) /\ (jobOwner[j] = g) /\ (jobState[j] = "done")
                       THEN /\ jobOwner' = [jobOwner EXCEPT ![j] = 0]
                            /\ jobState' = [jobState EXCEPT ![j] = "idle"]
                       ELSE /\ TRUE
                            /\ UNCHANGED << jobOwner, jobState >>
           /\ UNCHANGED <<active, lastGen, lastWriter, draining, dead, issued, owner, shadowOwner, sigma>>
        \/ /\ \E p \in Plugins:
                \E g \in Gens:
                  \E op \in Ops:
                    IF active[p] = g
                       THEN /\ sigma' = [sigma EXCEPT ![p] = [gen |-> g, op |-> op]]
                            /\ lastWriter' = [lastWriter EXCEPT ![p] = g]
                       ELSE /\ TRUE
                            /\ UNCHANGED << lastWriter, sigma >>
           /\ UNCHANGED <<active, lastGen, draining, dead, issued, owner, shadowOwner, jobOwner, jobState>>

Spec == Init /\ [][Next]_vars

\* END TRANSLATION

(***************************************************************************)
(* 安全不变量（SPEC §4 I1–I9）。所有 Ii 都是状态谓词，Safety 为合取。      *)
(* 仅靠状态不变量无法表达的迁移性质（例如“lastGen 只由 Attach 递增”、      *)
(* “pending 不可被 ReclaimDone 回收”）由动作定义/守卫直接给出；详细映射和 *)
(* 哪些是表示层定理、哪些是检查项见 RESULTS.md 的 I1–I9 对照表。           *)
(***************************************************************************)

\* 参考资源归属表与 pluscal 模型实际表一致（资源守卫可靠性）。
ResourceGuardFaithful ==
  \A p \in Plugins :
    \A s \in Slots :
      owner[p][s] = shadowOwner[p][s]

\* I1 单一活动写者：active 表至多一个非零代（函数表示保证）；所有派生
\* 归属（资源 owner、lastWriter）只能指向当前 active 代。Submit/Unregister 等
\* 的“只允许 active token 成功”由各动作的守卫保证。
I1_SingleActive ==
  \A p \in Plugins :
    /\ active[p] \in 0..MaxGen
    /\ \A s \in Slots : (owner[p][s] = 0) \/ (owner[p][s] = active[p])
    /\ (lastWriter[p] = 0) \/ (lastWriter[p] = active[p])

\* I2 代次单调：active 要么 0 要么等于 lastGen；已签发集合是 1..lastGen 的
\* 无空洞前缀（issued 是幽灵量，只在 Attach 成功时加入新代）；draining/dead
\* 只包含已签发的代。lastGen 的“只增”与“新代严格大于旧 lastGen”由 Attach
\* 动作（g' = lastGen+1，且 lastGen 无其他赋值）保证。
I2_GenerationMonotone ==
  \A p \in Plugins :
    /\ (active[p] = 0) \/ (active[p] = lastGen[p])
    /\ lastGen[p] \in 0..MaxGen
    /\ \A g \in Gens : (g \in issued[p]) <=> (g <= lastGen[p])
    /\ \A g \in draining[p] : g <= lastGen[p]
    /\ \A g \in dead[p] : g <= lastGen[p]

\* I3 资源归属当前：非空槽的 owner 必为当前 active 代；draining/dead 代不拥有
\* 任何资源；非零 owner 不会超过 lastGen。
I3_ResourceOwnerCurrent ==
  \A p \in Plugins :
    \A s \in Slots :
      /\ owner[p][s] <= lastGen[p]
      /\ (owner[p][s] /= 0) => (owner[p][s] = active[p])
      /\ (owner[p][s] /= 0) =>
           (~(owner[p][s] \in draining[p]) /\ ~(owner[p][s] \in dead[p]))

\* I4 资源槽独占：每个 (p,s) 在表示上只有单个 owner 值（owner 是函数），
\* 且实际 owner 与参考归属表一致；参考表的值只能是 0 或当前 active 代。
\* 因为 I3+I4 使非空槽的 owner 等于 active，冲突 Register 只可能是同一活动
\* 代重复注册（owner 不变）或错误/旧 token（被守卫拒绝），不会覆盖其他代。
I4_ResourceExclusive ==
  /\ ResourceGuardFaithful
  /\ \A p \in Plugins, s \in Slots :
       /\ shadowOwner[p][s] <= lastGen[p]
       /\ (shadowOwner[p][s] /= 0) => (shadowOwner[p][s] = active[p])

\* I5 写者当前：lastWriter 非零必等于 active；lastWriter 与最近提交到 sigma
\* 的代一致；sigma 只记录已签发代的提交。
I5_WriterCurrent ==
  \A p \in Plugins :
    /\ lastWriter[p] <= lastGen[p]
    /\ (lastWriter[p] /= 0) => (lastWriter[p] = active[p])
    /\ (lastWriter[p] /= 0) => (sigma[p].gen = lastWriter[p])
    /\ sigma[p].gen <= lastGen[p]

\* 任务表一致性：idle <=> owner=0；pending/done 的 owner 是已签发代，且
\* 必须属于该 job 绑定的插件（JobPlugin[j]）；状态只在三值枚举中。
JobTableConsistent ==
  \A j \in Jobs :
    /\ jobState[j] \in {"idle", "pending", "done"}
    /\ (jobState[j] = "idle") <=> (jobOwner[j] = 0)
    /\ (jobOwner[j] /= 0) => (jobOwner[j] <= lastGen[JobPlugin[j]])

\* I6 迟到结果不污染：正确模型下 Apply 仅在 Active(p)=g、jobOwner=g、done 时
\* 提交；这里检查其状态后果——WriterCurrent 成立（旧代/重复/未完成/错 owner
\* 的 Apply 不能留下旧代写者或改写 sigma）且任务表保持一致。DefectStaleApply
\* 配置直接违反 I5/I6 的 WriterCurrent 合取项。
I6_StaleApplyNoEffect ==
  /\ I5_WriterCurrent
  /\ JobTableConsistent

\* I7 生命周期单调：Draining 与 Dead 不交；active 代不在 Draining/Dead；
\* Draining/Dead 代不拥有任何资源（排空完成后旧代无资源）。只进不退
\* （Active->Draining->Dead、重复 Detach/FinishDrain 幂等）由动作结构保证：
\* Dead 集合只增不减、FinishDrain 只从 draining 移入 dead、Attach 只产生
\* 从未签发的新代。
I7_LifecycleMonotone ==
  \A p \in Plugins :
    /\ draining[p] \cap dead[p] = {}
    /\ (active[p] /= 0) =>
         (~(active[p] \in draining[p]) /\ ~(active[p] \in dead[p]))
    /\ \A g \in (draining[p] \union dead[p]) :
         \A s \in Slots : owner[p][s] /= g

\* I8 回收安全：可观察状态部分是任务表一致性（owner 为已签发代且 idle<=>0）。
\* “仅自身 done 可回收、pending 不可回收/复用、旧代回收不改新代任务与 sigma”
\* 由 ReclaimDone 守卫 (JobPlugin[j]=p /\ jobOwner[j]=g /\ jobState[j]="done")
\* 与只写 jobOwner[j]/jobState[j] 的动作体保证。
I8_ReclaimSafe ==
  JobTableConsistent

\* I9 失败卫生：无效调用全部是显式 skip；资源归属与参考表一致（迟到/错代
\* Unregister、重复/旧代 Detach 不能清掉新代槽）；任务表一致；WriterCurrent
\* 保证错误 Apply/TryWrite 不留下写者标记。DefectUnregisterGuard 与
\* DefectStaleDetach 分别直接违反 ResourceGuardFaithful。
I9_FailureHygiene ==
  /\ ResourceGuardFaithful
  /\ JobTableConsistent
  /\ \A p \in Plugins : (lastWriter[p] = 0) \/ (lastWriter[p] = active[p])

\* AllowOverlap 策略：FALSE 时，只要仍有活动会话，就不得存在 Draining 会话
\* （旧代必须先 FinishDrain 才能 Attach 新代）。TRUE 时此式恒真；此时模型
\* 经 Attach(gen1)->Detach(gen1)->Attach(gen2) 可达 active 与 draining 并存。
Policy_NoOverlap ==
  AllowOverlap \/ (\A p \in Plugins : (active[p] = 0) \/ (draining[p] = {}))

\* 全部正确配置需检查的不变量合取。
Safety ==
  /\ I1_SingleActive
  /\ I2_GenerationMonotone
  /\ I3_ResourceOwnerCurrent
  /\ I4_ResourceExclusive
  /\ I5_WriterCurrent
  /\ I6_StaleApplyNoEffect
  /\ I7_LifecycleMonotone
  /\ I8_ReclaimSafe
  /\ I9_FailureHygiene
  /\ Policy_NoOverlap

\* Apalache 专用等价包装：Apalache 的 VCGen 会把 Safety 的顶层合取拆成 37
\* 个独立 VC（逐状态逐 VC 查询，极慢）；布尔等价包装与 Safety 语义完全相同，
\* 但只生成 1 个 VC，使 Apalache 能检查完整 Safety。TLC 仍直接检查 Safety。
ApalacheSafety == (Safety <=> TRUE)

\* 诊断用派生不变量（由 I5 蕴含，不加入 Safety，不改变迁移）：只在 active 非零
\* 时约束 lastWriter。用于补充得到“新代活动后旧代 Apply 仍写入”的反例轨迹
\* （DefectStaleApply 下，见 RESULTS.md）；正常配置与 Safety 一样恒真。
I5_WriterCurrentWhenActive ==
  \A p \in Plugins :
    (active[p] /= 0) => ((lastWriter[p] = 0) \/ (lastWriter[p] = active[p]))

=============================================================================
