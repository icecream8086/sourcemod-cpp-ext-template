--------------------------- MODULE Callbacks ----------------------------
(***************************************************************************)
(* 异步完成事件、任务票号与执行接口（含联合资源/排空/句柄）的 PlusCal    *)
(* 有限模型。规格来源：formal/callbacks/SPEC.md（下称 SPEC）§2–§4。      *)
(* 有限实例可用 pcal.trans、TLC 2.19 与 Apalache 0.63.0 检查；配置与     *)
(* 工具安装由使用者自行准备。                                            *)
(*                                                                         *)
(* 单主线程串行状态机：一个 PlusCal 进程用 while TRUE + either 每步选择 *)
(* SPEC §3 的一个命令（全部 12 个命令）；无 FAIR/SF/WF，不证明活性。     *)
(* Complete 是可在任意时刻交错的主线程事件（可迟到/重复/乱序/来自旧代）。*)
(*                                                                         *)
(* 有限常量：Plugins / ResSlots / Slots / Jobs / Ops / MaxSessGen /       *)
(* MaxSlotGen / MaxEpoch / MaxTicket 与配置常量 AllowOverlap、            *)
(* DefectIgnoreTicket、DefectCompleteOverwriteDone、                      *)
(* DefectIgnoreCounterBound。                                                    *)
(*   SessGens = 1..MaxSessGen, SlotGens = 1..MaxSlotGen,                   *)
(*   Epochs = 0..MaxEpoch, Tickets = 0..MaxTicket。                        *)
(* 所有 with 参数域只取这些有界集合（另含 Tickets 的 0 与 Ops）：          *)
(*   DetachSession/FinishDrain/Register/Unregister/Submit/ReclaimDone/    *)
(*   TryCommit 的 g∈SessGens；DetachHandle 的 g∈SlotGens；Submit 的       *)
(*   hg∈SlotGens、he∈Epochs；Complete 的 ticket∈Tickets、op∈Ops。         *)
(* g=0、h.gen=0、h.epoch>MaxEpoch、越界 ticket 不作为调用参数出现         *)
(* （SPEC §6.7），这些未建模的无效输入不在本模型结论内。                 *)
(*                                                                         *)
(* 状态变量（初值见下，mem 固定从空集开始；SPEC 允许调用者给初值，具体  *)
(* 有限实例选择 {}）：                                                    *)
(*   active/sessGen: P -> Int；draining/dead: P -> Set(Int)；              *)
(*   owner: P -> R -> Int（0 空闲，否则为持有资源的会话代次）；            *)
(*   live: S -> Bool；gen: S -> Int；epoch: Int；                         *)
(*   jobState: J -> {"idle","pending","done"}；                           *)
(*   jobOwner[j]: none=NoneOwner，或 Submit 时捕获的 (p,g,h) record；      *)
(*   jobTicket[j]: 每任务槽票号高水位（初 0，Submit 成功严格 +1）；       *)
(*   jobPayload[j]: 0=none，否则 accepted Complete 写入的 op∈Ops；       *)
(*   mem: Set(Int)（领域状态；Commit(op,m)=m∪{op}）；                     *)
(*   lastCommit: none 或最近成功 TryCommit 的 (p,g,h)（幽灵量，不参与    *)
(*     业务守卫）；                                                         *)
(*   confirmedTicket[j]、sealedPayload[j]：完成事件诊断幽灵量（不参与任何 *)
(*     守卫）。accepted Complete 更新；Submit/ReclaimDone/TryCommit 清 0。 *)
(*   unregisteredOnce[p][r]：可达性见证用幽灵量（初 FALSE；仅 Unregister *)
(*     成功时置 TRUE，从不复位/不参与业务守卫），用于让“先 Register 再     *)
(*     Unregister”的生命周期轨迹成为可检查见证。                          *)
(*                                                                         *)
(* 动作守卫与成功效果（全部失败/无效分支为显式 else skip，整个状态恒等， *)
(* 包括幽灵量；细节与 SPEC §3 对照见 README.md）：                        *)
(*   Attach(p): active[p]=0 ∧ (DefectIgnoreCounterBound ∨ sessGen<Max) ∧   *)
(*              (AllowOverlap ∨ draining[p]={}) → g=sessGen+1；            *)
(*              active[p]:=g, sessGen[p]:=g, 清 lastCommit；否则 skip。    *)
(*   DetachSession(p,g): active[p]=g (g∈SessGens>0) → active[p]:=0，清    *)
(*              owner[p,*]=g 的资源槽，draining[p] 加入 g，清 lastCommit； *)
(*              否则 skip。保留 sessGen/dead/句柄/任务/mem。               *)
(*   FinishDrain(p,g): g∈draining[p] → draining[p] 移除 g、dead[p] 加入 g； *)
(*              不改 active/sessGen/资源/句柄/任务/mem/lastCommit；否则    *)
(*              skip。                                                     *)
(*   Register(p,g,r): active[p]=g ∧ owner[p][r]=0 → owner=g；否则 skip。   *)
(*   Unregister(p,g,r): active[p]=g ∧ owner[p][r]=g → owner=0，并把     *)
(*              unregisteredOnce[p][r]:=TRUE（幽灵）；否则 skip。          *)
(*   Bind(s): live[s]=FALSE ∧ (DefectIgnoreCounterBound ∨ gen<Max) →        *)
(*              gen+1、live=TRUE、清 lastCommit；否则 skip。               *)
(*   DetachHandle(s,g): live[s] ∧ gen[s]=g → live=FALSE、保留 gen、清   *)
(*              lastCommit；否则 skip。                                     *)
(*   NewEpoch(): DefectIgnoreCounterBound ∨ epoch<Max → epoch+1、清      *)
(*              lastCommit；否则 skip；不动 live/gen/会话/资源/任务/mem。 *)
(*   Submit(p,g,s,hg,he,j): active[p]=g（g∈SessGens）∧ idle[j] ∧         *)
(*              ValidHandle([s,hg,he])（live[s] ∧ gen[s]=hg ∧ hg>0 ∧    *)
(*              he=epoch）∧ (DefectIgnoreCounterBound ∨ jobTicket<Max) → *)
(*              jobTicket+1、pending、jobOwner=(p,g,h) 捕获句柄 record、   *)
(*              jobPayload=0、confirmedTicket/sealedPayload=0；否则 skip。 *)
(*              返回的新票号由 jobTicket[j] 当前值表示（成功才 +1）。    *)
(*   Complete(j,ticket,op): 接受 iff pending ∧ ticket=jobTicket[j] →      *)
(*              done、jobPayload=op、confirmedTicket=ticket、            *)
(*              sealedPayload=op；否则（idle/done/错票）skip。            *)
(*              正常配置下 done 后重复完成不改变任何状态。               *)
(*   ReclaimDone(p,g,j): done[j] ∧ owner[j].p=p ∧ owner[j].g=g → idle、 *)
(*              owner清 NoneOwner、payload=0、confirmedTicket/sealedPayload=0； *)
(*              jobTicket 保留；不要求 active；不改 mem/lastCommit；否则   *)
(*              skip（pending 不可回收）。                                 *)
(*   TryCommit(p,g,j): active[p]=g（g∈SessGens）∧ done[j] ∧              *)
(*              jobOwner=(p,g,h) ∧ ValidHandle(h) ∧ payload≠0 →          *)
(*              mem:=mem∪{payload[j]}、lastCommit:=jobOwner[j]、job 回    *)
(*              idle、owner清、payload/诊断清 0；jobTicket 保留；否则     *)
(*              skip。无 op 参数；句柄只用 jobOwner[j].h 捕获值，不从    *)
(*              当前 slot/gen/epoch 重拼。                                *)
(*                                                                         *)
(* 缺陷开关（默认 FALSE；正确配置全部 FALSE；每个缺陷配置只开一个）：    *)
(*   DefectIgnoreTicket: Complete 去掉 ticket=jobTicket[j] 检查，仍要求   *)
(*       jobState[j]=pending；被接受的（可能旧票/0 票）事件照实写入       *)
(*       confirmedTicket:=ticket、sealedPayload:=op，使 K4 的             *)
(*       done⇒confirmedTicket=jobTicket 失败（新 pending 任务被旧票 1 提前 *)
(*       置 done）。其余动作/守卫保持正确。                               *)
(*   DefectCompleteOverwriteDone: Complete 在 ticket=jobTicket[j] 时允许 *)
(*       done 状态重写 payload（idle/错票仍拒绝）；重写分支只改           *)
(*       jobPayload，不更新 sealedPayload/confirmedTicket（seal 只在首次 *)
(*       pending→done 写入），使 K4 的 done⇒payload=sealedPayload 失败。 *)
(*   DefectIgnoreCounterBound: 同时去掉 Attach/Bind/NewEpoch/Submit 四个  *)
(*       上界守卫（sessGen<MaxSessGen、gen<MaxSlotGen、epoch<MaxEpoch、   *)
(*       jobTicket<MaxTicket）；到达上界仍 +1（不回绕），其余守卫保持。 *)
(*       其它配置该开关 FALSE，达界走显式 skip（fail-closed 抽象）。     *)
(*                                                                         *)
(* 安全不变量 Safety（SPEC §4 的状态后果）：StateRanges、                  *)
(* K1_SessionResourceAccounting、K2_HandleAccounting、K3_JobAccounting、  *)
(* K4_CompletionSound、K5_CommitSound 的合取。K6 结果/失败卫生由每个     *)
(* 动作的守卫与显式 else skip 编码（失败分支保持全状态恒等，TLC 穷尽   *)
(* 可达图/自环与 Apalache 有界检查覆盖），不是单独的状态谓词。K7 非空真  *)
(* 与成功路径由独立 reach_* 配置（INVARIANT *Unreachable）给出反例轨迹。 *)
(* 缺陷使 Safety 在可达状态上可证伪（K4 或 K1/K2/K3 上界/范围）。         *)
(* 本模型不具机制化 refinement 证明（TLA 侧按 SPEC §7 不要求）。          *)
(*                                                                         *)
(* PlusCal 源码在下；其后的 BEGIN/END TRANSLATION 标记之间由 pcal.trans *)
(* 生成。Apalache 需要 CONSTANTS/VARIABLES/主要算子上的 @type 注释；     *)
(* 重译后应恢复 Apalache 所需的 @type 注释。                           *)
(***************************************************************************)
EXTENDS Naturals, FiniteSets

CONSTANTS
  \* @type: Set(Str);
  Plugins,
  \* @type: Set(Str);
  ResSlots,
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
  \* @type: Int;
  MaxTicket,
  \* @type: Bool;
  AllowOverlap,
  \* @type: Bool;
  DefectIgnoreTicket,
  \* @type: Bool;
  DefectCompleteOverwriteDone,
  \* @type: Bool;
  DefectIgnoreCounterBound

SessGens == 1..MaxSessGen
SlotGens == 1..MaxSlotGen
Epochs == 0..MaxEpoch
Tickets == 0..MaxTicket

\* none 的规范表示：空插件/0 代/空句柄（slot=""、gen=0、epoch=0）。
\* @type: {slot: Str, gen: Int, epoch: Int};
NoneHandle == [slot |-> "", gen |-> 0, epoch |-> 0]
\* @type: {p: Str, g: Int, h: {slot: Str, gen: Int, epoch: Int}};
NoneOwner == [p |-> "", g |-> 0, h |-> NoneHandle]

\* 具体有限纯提交函数：把操作标签加入领域状态（SPEC §2 commit 的一个实例）。
\* @type: (Int, Set(Int)) => Set(Int);
Commit(op, m) == m \union {op}

(*--algorithm Callbacks
variables
  active = [p \in Plugins |-> 0];
  sessGen = [p \in Plugins |-> 0];
  draining = [p \in Plugins |-> {}];
  dead = [p \in Plugins |-> {}];
  owner = [p \in Plugins |-> [r \in ResSlots |-> 0]];
  live = [s \in Slots |-> FALSE];
  gen = [s \in Slots |-> 0];
  epoch = 0;
  jobState = [j \in Jobs |-> "idle"];
  jobOwner = [j \in Jobs |-> NoneOwner];
  jobTicket = [j \in Jobs |-> 0];
  jobPayload = [j \in Jobs |-> 0];
  mem = {};
  lastCommit = NoneOwner;
  confirmedTicket = [j \in Jobs |-> 0];
  sealedPayload = [j \in Jobs |-> 0];
  unregisteredOnce = [p \in Plugins |-> [r \in ResSlots |-> FALSE]];

begin
  Loop:
  while TRUE do
    either
      \* ---- Attach(p)：active=0、代次未达界、overlap 或无需排空 ------
      with p \in Plugins do
        if (active[p] = 0)
           /\ (DefectIgnoreCounterBound \/ (sessGen[p] < MaxSessGen))
           /\ (AllowOverlap \/ (draining[p] = {}))
        then
          active[p] := sessGen[p] + 1;
          sessGen[p] := sessGen[p] + 1;
          lastCommit := NoneOwner;
        else
          \* 已有活动会话/非 overlap 且仍在排空/代次达界：整状态不变。
          skip;
        end if;
      end with;
    or
      \* ---- DetachSession(p,g)：仅吊销当前活动代；清本代资源；加 draining -
      with p \in Plugins, g \in SessGens do
        if active[p] = g then
          active[p] := 0;
          owner := [owner EXCEPT ![p] =
                     [r2 \in ResSlots |-> IF owner[p][r2] = g THEN 0 ELSE owner[p][r2]]];
          draining[p] := draining[p] \union {g};
          lastCommit := NoneOwner;
        else
          \* 旧代/错误代/重复/未 attach：整状态不变。
          skip;
        end if;
      end with;
    or
      \* ---- FinishDrain(p,g)：仅把 draining 中的 g 转入 dead -----------
      with p \in Plugins, g \in SessGens do
        if g \in draining[p] then
          draining[p] := draining[p] \ {g};
          dead[p] := dead[p] \union {g};
        else
          \* 未处于 draining/重复/错误代：整状态不变。
          skip;
        end if;
      end with;
    or
      \* ---- Register(p,g,r)：活动代会话独占登记资源 ------------------
      with p \in Plugins, g \in SessGens, r \in ResSlots do
        if (active[p] = g) /\ (owner[p][r] = 0) then
          owner := [owner EXCEPT ![p] = [owner[p] EXCEPT ![r] = g]];
        else
          \* 非活动代/资源已被占用：整状态不变。
          skip;
        end if;
      end with;
    or
      \* ---- Unregister(p,g,r)：仅活动代释放自己持有的资源 ------------
      with p \in Plugins, g \in SessGens, r \in ResSlots do
        if (active[p] = g) /\ (owner[p][r] = g) then
          owner := [owner EXCEPT ![p] = [owner[p] EXCEPT ![r] = 0]];
          \* 只读可达性幽灵：记录曾成功 Unregister；不参与任何守卫。
          unregisteredOnce := [unregisteredOnce EXCEPT ![p] =
                                 [unregisteredOnce[p] EXCEPT ![r] = TRUE]];
        else
          \* 空槽/错代/旧代：整状态不变（含幽灵）。
          skip;
        end if;
      end with;
    or
      \* ---- Bind(s)：仅空槽且 gen 未达界时绑定下一代 ------------------
      with s \in Slots do
        if (live[s] = FALSE)
           /\ (DefectIgnoreCounterBound \/ (gen[s] < MaxSlotGen))
        then
          gen[s] := gen[s] + 1;
          live[s] := TRUE;
          lastCommit := NoneOwner;
        else
          \* 活槽再次 Bind 或 gen 达界：整状态不变（不覆盖活动句柄）。
          skip;
        end if;
      end with;
    or
      \* ---- DetachHandle(s,g)：仅 live 且 gen=g；保留 gen，清 lastCommit -
      with s \in Slots, g \in SlotGens do
        if live[s] /\ (gen[s] = g) then
          live[s] := FALSE;
          lastCommit := NoneOwner;
        else
          \* 旧代/错误代/重复/空槽：整状态不变（不杀新 Bind）。
          skip;
        end if;
      end with;
    or
      \* ---- NewEpoch()：epoch+1 并清 lastCommit；达界则 skip ----------
      if DefectIgnoreCounterBound \/ (epoch < MaxEpoch) then
        epoch := epoch + 1;
        lastCommit := NoneOwner;
      else
        skip;
      end if;
    or
      \* ---- Submit(p,g,s,hg,he,j)：活动会话+idle+有效句柄+票号未达界 --
      with p \in Plugins, g \in SessGens, s \in Slots, hg \in SlotGens,
           he \in Epochs, j \in Jobs do
        if (active[p] = g)
           /\ (jobState[j] = "idle")
           /\ live[s] /\ (gen[s] = hg) /\ (hg > 0) /\ (he = epoch)
           /\ (DefectIgnoreCounterBound \/ (jobTicket[j] < MaxTicket))
        then
          \* 记录新票号并捕获完整句柄 h=(s,hg,he)；返回到 jobTicket[j]。
          jobTicket[j] := jobTicket[j] + 1;
          jobState[j] := "pending";
          jobOwner[j] := [p |-> p, g |-> g,
                          h |-> [slot |-> s, gen |-> hg, epoch |-> he]];
          jobPayload[j] := 0;
          confirmedTicket[j] := 0;
          sealedPayload[j] := 0;
        else
          \* 旧会话/占用任务槽/无效句柄/票号达界：整状态不变。
          skip;
        end if;
      end with;
    or
      \* ---- Complete(j,ticket,op)：pending 且票号匹配才接受一次 -------
      with j \in Jobs, ticket \in Tickets, op \in Ops do
        if (jobState[j] = "pending")
           /\ (DefectIgnoreTicket \/ (ticket = jobTicket[j]))
        then
          \* 接受事件：置 done，保存载荷，并记录被接受事件的诊断幽灵。
          jobState[j] := "done";
          jobPayload[j] := op;
          confirmedTicket[j] := ticket;
          sealedPayload[j] := op;
        else
          if DefectCompleteOverwriteDone
             /\ (jobState[j] = "done")
             /\ (ticket = jobTicket[j])
          then
            \* 缺陷：done 后票号匹配的重复完成重写 payload；seal 不改。
            jobPayload[j] := op;
          else
            \* idle/done（正常配置）或票号不匹配/越界：整状态不变。
            skip;
          end if;
        end if;
      end with;
    or
      \* ---- ReclaimDone(p,g,j)：仅 done 且 owner 的 p/g 匹配 ------------
      with p \in Plugins, g \in SessGens, j \in Jobs do
        if (jobState[j] = "done")
           /\ (jobOwner[j].p = p)
           /\ (jobOwner[j].g = g)
        then
          jobState[j] := "idle";
          jobOwner[j] := NoneOwner;
          jobPayload[j] := 0;
          confirmedTicket[j] := 0;
          sealedPayload[j] := 0;
        else
          \* pending/idle/错误 owner：整状态不变（pending 不可回收）。
          skip;
        end if;
      end with;
    or
      \* ---- TryCommit(p,g,j)：双门禁 + done/owner/句柄 + 捕获载荷 ------
      with p \in Plugins, g \in SessGens, j \in Jobs do
        \* 守卫在任何赋值之前求值；句柄只读 jobOwner[j].h 捕获值。
        if (active[p] = g)
           /\ (jobState[j] = "done")
           /\ (jobOwner[j].p = p)
           /\ (jobOwner[j].g = g)
           /\ (jobOwner[j].h.slot \in Slots)
           /\ live[jobOwner[j].h.slot]
           /\ (gen[jobOwner[j].h.slot] = jobOwner[j].h.gen)
           /\ (jobOwner[j].h.gen > 0)
           /\ (jobOwner[j].h.epoch = epoch)
           /\ (jobPayload[j] /= 0)
        then
          \* 无 op 参数：只提交 jobPayload[j]（accepted Complete 捕获值）。
          mem := mem \union {jobPayload[j]};
          lastCommit := jobOwner[j];
          jobState[j] := "idle";
          jobOwner[j] := NoneOwner;
          jobPayload[j] := 0;
          confirmedTicket[j] := 0;
          sealedPayload[j] := 0;
        else
          \* 任一门禁/任务条件不满足：整状态不变（不消费任务、不写 mem）。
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
  \* @type: Str -> Set(Int);
  draining,
  \* @type: Str -> Set(Int);
  dead,
  \* @type: Str -> (Str -> Int);
  owner,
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
  \* @type: Str -> Int;
  jobTicket,
  \* @type: Str -> Int;
  jobPayload,
  \* @type: Set(Int);
  mem,
  \* @type: {p: Str, g: Int, h: {slot: Str, gen: Int, epoch: Int}};
  lastCommit,
  \* @type: Str -> Int;
  confirmedTicket,
  \* @type: Str -> Int;
  sealedPayload,
  \* @type: Str -> (Str -> Bool);
  unregisteredOnce

vars == << active, sessGen, draining, dead, owner, live, gen, epoch, jobState,
           jobOwner, jobTicket, jobPayload, mem, lastCommit, confirmedTicket,
           sealedPayload, unregisteredOnce >>

Init == (* Global variables *)
        /\ active = [p \in Plugins |-> 0]
        /\ sessGen = [p \in Plugins |-> 0]
        /\ draining = [p \in Plugins |-> {}]
        /\ dead = [p \in Plugins |-> {}]
        /\ owner = [p \in Plugins |-> [r \in ResSlots |-> 0]]
        /\ live = [s \in Slots |-> FALSE]
        /\ gen = [s \in Slots |-> 0]
        /\ epoch = 0
        /\ jobState = [j \in Jobs |-> "idle"]
        /\ jobOwner = [j \in Jobs |-> NoneOwner]
        /\ jobTicket = [j \in Jobs |-> 0]
        /\ jobPayload = [j \in Jobs |-> 0]
        /\ mem = {}
        /\ lastCommit = NoneOwner
        /\ confirmedTicket = [j \in Jobs |-> 0]
        /\ sealedPayload = [j \in Jobs |-> 0]
        /\ unregisteredOnce = [p \in Plugins |-> [r \in ResSlots |-> FALSE]]

Next == \/ /\ \E p \in Plugins:
                IF (active[p] = 0)
                   /\ (DefectIgnoreCounterBound \/ (sessGen[p] < MaxSessGen))
                   /\ (AllowOverlap \/ (draining[p] = {}))
                   THEN /\ active' = [active EXCEPT ![p] = sessGen[p] + 1]
                        /\ sessGen' = [sessGen EXCEPT ![p] = sessGen[p] + 1]
                        /\ lastCommit' = NoneOwner
                   ELSE /\ TRUE
                        /\ UNCHANGED << active, sessGen, lastCommit >>
           /\ UNCHANGED <<draining, dead, owner, live, gen, epoch, jobState, jobOwner, jobTicket, jobPayload, mem, confirmedTicket, sealedPayload, unregisteredOnce>>
        \/ /\ \E p \in Plugins:
                \E g \in SessGens:
                  IF active[p] = g
                     THEN /\ active' = [active EXCEPT ![p] = 0]
                          /\ owner' = [owner EXCEPT ![p] =
                                        [r2 \in ResSlots |-> IF owner[p][r2] = g THEN 0 ELSE owner[p][r2]]]
                          /\ draining' = [draining EXCEPT ![p] = draining[p] \union {g}]
                          /\ lastCommit' = NoneOwner
                     ELSE /\ TRUE
                          /\ UNCHANGED << active, draining, owner,
                                          lastCommit >>
           /\ UNCHANGED <<sessGen, dead, live, gen, epoch, jobState, jobOwner, jobTicket, jobPayload, mem, confirmedTicket, sealedPayload, unregisteredOnce>>
        \/ /\ \E p \in Plugins:
                \E g \in SessGens:
                  IF g \in draining[p]
                     THEN /\ draining' = [draining EXCEPT ![p] = draining[p] \ {g}]
                          /\ dead' = [dead EXCEPT ![p] = dead[p] \union {g}]
                     ELSE /\ TRUE
                          /\ UNCHANGED << draining, dead >>
           /\ UNCHANGED <<active, sessGen, owner, live, gen, epoch, jobState, jobOwner, jobTicket, jobPayload, mem, lastCommit, confirmedTicket, sealedPayload, unregisteredOnce>>
        \/ /\ \E p \in Plugins:
                \E g \in SessGens:
                  \E r \in ResSlots:
                    IF (active[p] = g) /\ (owner[p][r] = 0)
                       THEN /\ owner' = [owner EXCEPT ![p] = [owner[p] EXCEPT ![r] = g]]
                       ELSE /\ TRUE
                            /\ owner' = owner
           /\ UNCHANGED <<active, sessGen, draining, dead, live, gen, epoch, jobState, jobOwner, jobTicket, jobPayload, mem, lastCommit, confirmedTicket, sealedPayload, unregisteredOnce>>
        \/ /\ \E p \in Plugins:
                \E g \in SessGens:
                  \E r \in ResSlots:
                    IF (active[p] = g) /\ (owner[p][r] = g)
                       THEN /\ owner' = [owner EXCEPT ![p] = [owner[p] EXCEPT ![r] = 0]]
                            /\ unregisteredOnce' = [unregisteredOnce EXCEPT ![p] =
                                                      [unregisteredOnce[p] EXCEPT ![r] = TRUE]]
                       ELSE /\ TRUE
                            /\ UNCHANGED << owner, unregisteredOnce >>
           /\ UNCHANGED <<active, sessGen, draining, dead, live, gen, epoch, jobState, jobOwner, jobTicket, jobPayload, mem, lastCommit, confirmedTicket, sealedPayload>>
        \/ /\ \E s \in Slots:
                IF (live[s] = FALSE)
                   /\ (DefectIgnoreCounterBound \/ (gen[s] < MaxSlotGen))
                   THEN /\ gen' = [gen EXCEPT ![s] = gen[s] + 1]
                        /\ live' = [live EXCEPT ![s] = TRUE]
                        /\ lastCommit' = NoneOwner
                   ELSE /\ TRUE
                        /\ UNCHANGED << live, gen, lastCommit >>
           /\ UNCHANGED <<active, sessGen, draining, dead, owner, epoch, jobState, jobOwner, jobTicket, jobPayload, mem, confirmedTicket, sealedPayload, unregisteredOnce>>
        \/ /\ \E s \in Slots:
                \E g \in SlotGens:
                  IF live[s] /\ (gen[s] = g)
                     THEN /\ live' = [live EXCEPT ![s] = FALSE]
                          /\ lastCommit' = NoneOwner
                     ELSE /\ TRUE
                          /\ UNCHANGED << live, lastCommit >>
           /\ UNCHANGED <<active, sessGen, draining, dead, owner, gen, epoch, jobState, jobOwner, jobTicket, jobPayload, mem, confirmedTicket, sealedPayload, unregisteredOnce>>
        \/ /\ IF DefectIgnoreCounterBound \/ (epoch < MaxEpoch)
                 THEN /\ epoch' = epoch + 1
                      /\ lastCommit' = NoneOwner
                 ELSE /\ TRUE
                      /\ UNCHANGED << epoch, lastCommit >>
           /\ UNCHANGED <<active, sessGen, draining, dead, owner, live, gen, jobState, jobOwner, jobTicket, jobPayload, mem, confirmedTicket, sealedPayload, unregisteredOnce>>
        \/ /\ \E p \in Plugins:
                \E g \in SessGens:
                  \E s \in Slots:
                    \E hg \in SlotGens:
                      \E he \in Epochs:
                        \E j \in Jobs:
                          IF (active[p] = g)
                             /\ (jobState[j] = "idle")
                             /\ live[s] /\ (gen[s] = hg) /\ (hg > 0) /\ (he = epoch)
                             /\ (DefectIgnoreCounterBound \/ (jobTicket[j] < MaxTicket))
                             THEN /\ jobTicket' = [jobTicket EXCEPT ![j] = jobTicket[j] + 1]
                                  /\ jobState' = [jobState EXCEPT ![j] = "pending"]
                                  /\ jobOwner' = [jobOwner EXCEPT ![j] = [p |-> p, g |-> g,
                                                                          h |-> [slot |-> s, gen |-> hg, epoch |-> he]]]
                                  /\ jobPayload' = [jobPayload EXCEPT ![j] = 0]
                                  /\ confirmedTicket' = [confirmedTicket EXCEPT ![j] = 0]
                                  /\ sealedPayload' = [sealedPayload EXCEPT ![j] = 0]
                             ELSE /\ TRUE
                                  /\ UNCHANGED << jobState, jobOwner,
                                                  jobTicket, jobPayload,
                                                  confirmedTicket,
                                                  sealedPayload >>
           /\ UNCHANGED <<active, sessGen, draining, dead, owner, live, gen, epoch, mem, lastCommit, unregisteredOnce>>
        \/ /\ \E j \in Jobs:
                \E ticket \in Tickets:
                  \E op \in Ops:
                    IF (jobState[j] = "pending")
                       /\ (DefectIgnoreTicket \/ (ticket = jobTicket[j]))
                       THEN /\ jobState' = [jobState EXCEPT ![j] = "done"]
                            /\ jobPayload' = [jobPayload EXCEPT ![j] = op]
                            /\ confirmedTicket' = [confirmedTicket EXCEPT ![j] = ticket]
                            /\ sealedPayload' = [sealedPayload EXCEPT ![j] = op]
                       ELSE /\ IF DefectCompleteOverwriteDone
                                  /\ (jobState[j] = "done")
                                  /\ (ticket = jobTicket[j])
                                  THEN /\ jobPayload' = [jobPayload EXCEPT ![j] = op]
                                  ELSE /\ TRUE
                                       /\ UNCHANGED jobPayload
                            /\ UNCHANGED << jobState, confirmedTicket,
                                            sealedPayload >>
           /\ UNCHANGED <<active, sessGen, draining, dead, owner, live, gen, epoch, jobOwner, jobTicket, mem, lastCommit, unregisteredOnce>>
        \/ /\ \E p \in Plugins:
                \E g \in SessGens:
                  \E j \in Jobs:
                    IF (jobState[j] = "done")
                       /\ (jobOwner[j].p = p)
                       /\ (jobOwner[j].g = g)
                       THEN /\ jobState' = [jobState EXCEPT ![j] = "idle"]
                            /\ jobOwner' = [jobOwner EXCEPT ![j] = NoneOwner]
                            /\ jobPayload' = [jobPayload EXCEPT ![j] = 0]
                            /\ confirmedTicket' = [confirmedTicket EXCEPT ![j] = 0]
                            /\ sealedPayload' = [sealedPayload EXCEPT ![j] = 0]
                       ELSE /\ TRUE
                            /\ UNCHANGED << jobState, jobOwner, jobPayload,
                                            confirmedTicket, sealedPayload >>
           /\ UNCHANGED <<active, sessGen, draining, dead, owner, live, gen, epoch, jobTicket, mem, lastCommit, unregisteredOnce>>
        \/ /\ \E p \in Plugins:
                \E g \in SessGens:
                  \E j \in Jobs:
                    IF (active[p] = g)
                       /\ (jobState[j] = "done")
                       /\ (jobOwner[j].p = p)
                       /\ (jobOwner[j].g = g)
                       /\ (jobOwner[j].h.slot \in Slots)
                       /\ live[jobOwner[j].h.slot]
                       /\ (gen[jobOwner[j].h.slot] = jobOwner[j].h.gen)
                       /\ (jobOwner[j].h.gen > 0)
                       /\ (jobOwner[j].h.epoch = epoch)
                       /\ (jobPayload[j] /= 0)
                       THEN /\ mem' = (mem \union {jobPayload[j]})
                            /\ lastCommit' = jobOwner[j]
                            /\ jobState' = [jobState EXCEPT ![j] = "idle"]
                            /\ jobOwner' = [jobOwner EXCEPT ![j] = NoneOwner]
                            /\ jobPayload' = [jobPayload EXCEPT ![j] = 0]
                            /\ confirmedTicket' = [confirmedTicket EXCEPT ![j] = 0]
                            /\ sealedPayload' = [sealedPayload EXCEPT ![j] = 0]
                       ELSE /\ TRUE
                            /\ UNCHANGED << jobState, jobOwner, jobPayload,
                                            mem, lastCommit,
                                            confirmedTicket, sealedPayload >>
           /\ UNCHANGED <<active, sessGen, draining, dead, owner, live, gen, epoch, jobTicket, unregisteredOnce>>

Spec == Init /\ [][Next]_vars

\* END TRANSLATION

(***************************************************************************)
(* 有效谓词（SPEC §2）：                                                   *)
(*   SessionActive(p,g) ⇔ p∈Plugins ∧ g>0 ∧ active[p]=g                    *)
(*   ValidHandle(h) ⇔ h.slot∈Slots ∧ live[h.slot] ∧ gen[h.slot]=h.gen ∧    *)
(*                   h.gen>0 ∧ h.epoch=epoch                                *)
(* 句柄 record 的 slot 域守卫用 IF 写出，保证对 NoneHandle/非 Slots 槽全定义。 *)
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

(***************************************************************************)
(* 安全不变量（SPEC §4 K1–K5 的可检查状态后果）                           *)
(***************************************************************************)

\* 基本范围/类型合法状态：所有计数器/代次/集合/记录/载荷在有限域内。
StateRanges ==
  /\ \A p \in Plugins : active[p] \in 0..MaxSessGen
  /\ \A p \in Plugins : sessGen[p] \in 0..MaxSessGen
  /\ \A p \in Plugins : draining[p] \subseteq SessGens
  /\ \A p \in Plugins : dead[p] \subseteq SessGens
  /\ \A p \in Plugins : \A r \in ResSlots : owner[p][r] \in 0..MaxSessGen
  /\ \A s \in Slots : live[s] \in BOOLEAN
  /\ \A s \in Slots : gen[s] \in 0..MaxSlotGen
  /\ epoch \in Epochs
  /\ \A j \in Jobs : jobState[j] \in {"idle", "pending", "done"}
  /\ \A j \in Jobs : jobTicket[j] \in Tickets
  /\ \A j \in Jobs : jobPayload[j] \in ({0} \union Ops)
  /\ \A j \in Jobs :
       (jobOwner[j] = NoneOwner)
       \/ ( /\ jobOwner[j].p \in Plugins
            /\ jobOwner[j].g \in 0..MaxSessGen
            /\ jobOwner[j].h.slot \in Slots
            /\ jobOwner[j].h.gen \in 0..MaxSlotGen
            /\ jobOwner[j].h.epoch \in 0..MaxEpoch )
  /\ mem \subseteq Ops
  /\ (lastCommit = NoneOwner)
     \/ ( /\ lastCommit.p \in Plugins
          /\ lastCommit.g \in 0..MaxSessGen
          /\ lastCommit.h.slot \in Slots
          /\ lastCommit.h.gen \in 0..MaxSlotGen
          /\ lastCommit.h.epoch \in 0..MaxEpoch )
  /\ \A j \in Jobs : confirmedTicket[j] \in Tickets
  /\ \A j \in Jobs : sealedPayload[j] \in ({0} \union Ops)
  /\ \A p \in Plugins : \A r \in ResSlots : unregisteredOnce[p][r] \in BOOLEAN

\* K1 会话/资源/排空会计：active 为 0 或 sessGen；资源 owner 只属于当前
\* 活动代；draining/dead 代次在 1..sessGen，互不相交，且不含当前 active；
\* AllowOverlap=FALSE 时存在 draining 就不能有活动会话（Attach 必须等排空）。
K1_SessionResourceAccounting ==
  /\ \A p \in Plugins : (active[p] = 0) \/ (active[p] = sessGen[p])
  /\ \A p \in Plugins : active[p] <= sessGen[p]
  /\ \A p \in Plugins : \A r \in ResSlots :
       (owner[p][r] /= 0) => (active[p] = owner[p][r])
  /\ \A p \in Plugins : (draining[p] \intersect dead[p]) = {}
  /\ \A p \in Plugins : (active[p] /= 0) =>
       ((active[p] \notin draining[p]) /\ (active[p] \notin dead[p]))
  /\ \A p \in Plugins : \A g \in draining[p] : g <= sessGen[p]
  /\ \A p \in Plugins : \A g \in dead[p] : g <= sessGen[p]
  /\ (AllowOverlap = FALSE) =>
       (\A p \in Plugins : (active[p] = 0) \/ (draining[p] = {}))

\* K2 句柄/计数边界：gen、epoch 在 0..Max，live⇒gen>0，live 槽的当前
\* HandleOf(s) 有效；达界后 Bind/NewEpoch 仅 skip（由动作体编码）。
K2_HandleAccounting ==
  /\ \A s \in Slots : gen[s] \in 0..MaxSlotGen
  /\ \A s \in Slots : live[s] => (gen[s] > 0)
  /\ \A s \in Slots : live[s] =>
       ValidHandle([slot |-> s, gen |-> gen[s], epoch |-> epoch])
  /\ epoch \in Epochs

\* owner 记录形状：none，或 (p,g,h) 且 g∈1..sessGen[p]、h 为该会话代
\* 曾有效且不高于当前高水位的句柄（Submit 时捕获；后续可失效但不改写）。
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

\* K3 任务/票号会计：idle ⇔ owner=none；非 idle owner 形状正确；done
\* 有 op∈Ops 载荷，idle/pending 载荷=0；票号在 0..MaxTicket；done ⇒ owner存在。
K3_JobAccounting ==
  /\ \A j \in Jobs : (jobState[j] = "idle") <=> (jobOwner[j] = NoneOwner)
  /\ \A j \in Jobs : JobOwnerWellFormed(jobOwner[j])
  /\ \A j \in Jobs : (jobState[j] = "done") => (jobPayload[j] \in Ops)
  /\ \A j \in Jobs :
       ((jobState[j] = "idle") \/ (jobState[j] = "pending")) =>
       (jobPayload[j] = 0)
  /\ \A j \in Jobs : (jobState[j] = "done") => (jobOwner[j] /= NoneOwner)
  /\ \A j \in Jobs : jobTicket[j] \in Tickets
  /\ \A j \in Jobs : jobTicket[j] <= MaxTicket

\* K4 完成事件唯一/不改写（CompletionSound 的状态强形式）：
\*   done ⇒ confirmedTicket=jobTicket（被接受事件票号就是当前票号）
\*   done ⇒ jobPayload=sealedPayload（当前载荷是 pending→done 首次封存的载荷）
\*   done ⇔ sealedPayload∈Ops；非 done 时 sealedPayload=0。
K4_CompletionSound ==
  /\ \A j \in Jobs :
       (jobState[j] = "done") =>
       ( /\ confirmedTicket[j] = jobTicket[j]
          /\ jobPayload[j] = sealedPayload[j]
          /\ sealedPayload[j] \in Ops )
  /\ \A j \in Jobs :
       ((jobState[j] = "idle") \/ (jobState[j] = "pending")) =>
       (sealedPayload[j] = 0)

\* K5 提交门禁与载荷来源：lastCommit=none，或为当前活动会话下有效句柄
\* 的成功 TryCommit 记录（生命周期成功迁移清空）。TryCommit 无 op 参数，
\* 只提交 jobPayload[j]；mem 只在该完整门禁成功时经 Commit(payload,mem) 改变。
K5_CommitSound ==
  (lastCommit = NoneOwner)
  \/ ( /\ lastCommit.p \in Plugins
       /\ SessionActive(lastCommit.p, lastCommit.g)
       /\ ValidHandle(lastCommit.h) )

Safety ==
  /\ StateRanges
  /\ K1_SessionResourceAccounting
  /\ K2_HandleAccounting
  /\ K3_JobAccounting
  /\ K4_CompletionSound
  /\ K5_CommitSound

\* Apalache 专用等价包装：与 Safety 语义相同，只生成 1 个 VC（避免把顶层
\* 合取拆成多个 VC 逐状态查询）。TLC 直接检查 Safety。
ApalacheSafety == (Safety <=> TRUE)

(***************************************************************************)
(* K7 非空真/可达性见证（独立 reach_* 配置用 INVARIANT *Unreachable 反例） *)
(* 这些不是 Safety 的合取；exit 12 是预期的“到达见证状态”，不是 Safety 失败。 *)
(***************************************************************************)

\* 合法成功提交路径 Attach→Bind→Submit→Complete(1,1)→TryCommit 的末态：
\* mem={1}、lastCommit=(p,1,h(slot,1,0)) 且为当前活动会话下的有效句柄、
\* 所有任务 idle、票号高水位 1、载荷/诊断已清空。
CommitWitness ==
  /\ mem = {1}
  /\ lastCommit /= NoneOwner
  /\ lastCommit.p \in Plugins
  /\ lastCommit.g = 1
  /\ lastCommit.h.slot \in Slots
  /\ lastCommit.h.gen = 1
  /\ lastCommit.h.epoch = 0
  /\ SessionActive(lastCommit.p, 1)
  /\ ValidHandle(lastCommit.h)
  /\ \A j \in Jobs :
       (jobState[j] = "idle") /\ (jobTicket[j] = 1) /\ (jobPayload[j] = 0)

CommitUnreachable == ~CommitWitness

\* 联合资源/排空生命周期路径
\*   Attach→Register→Unregister→DetachSession→FinishDrain
\* 的末态见证：dead={1}、draining 空、active=0、sessGen=1，且曾成功
\* Unregister（幽灵 unregisteredOnce=TRUE）后 owner 回到 0；mem/lastCommit 未动。
LifecycleWitness ==
  /\ \E p \in Plugins :
       ( /\ dead[p] = {1}
          /\ draining[p] = {}
          /\ active[p] = 0
          /\ sessGen[p] = 1
          /\ \E r \in ResSlots :
               (unregisteredOnce[p][r] = TRUE) /\ (owner[p][r] = 0) )
  /\ \A j \in Jobs :
       (jobState[j] = "idle") /\ (jobPayload[j] = 0)
  /\ mem = {}
  /\ lastCommit = NoneOwner

LifecycleUnreachable == ~LifecycleWitness

\* 纯状态 overlap 见证（不含配置常量 AllowOverlap，故不是恒真/空真）：
\* 存在插件 p，当前新代 active[p]=sessGen[p]>1，旧代 g∈draining[p] 仍在
\* 排空且 g<active[p]（来自真实代次历史），并且旧代 g 的资源归属已被
\* DetachSession 清空（所有 r: owner[p][r]≠g；死代集合与资源/排空关系由
\* K1 约束）。AllowOverlap=TRUE 时 Attach(1)→DetachSession(1,1)→Attach(2)
\* 后可达（active=sessGen=2、draining={1}、owner=0）；AllowOverlap=FALSE
\* 时由 Attach 的 overlap 守卫与 K1 的 active=0∨draining=∅ 不可达。
\* 本谓词仅用于独立可达性/阻断配置（reach_overlap_full、
\* apalache_reach_overlap 期望 exit12；overlap_blocked_full 期望 exit0），
\* 不属于 Safety 合取。
OverlapWitness ==
  \E p \in Plugins :
    ( /\ active[p] = sessGen[p]
       /\ active[p] > 1
       /\ \E g \in draining[p] :
            ( /\ g < active[p]
               /\ \A r \in ResSlots : owner[p][r] /= g ) )

OverlapUnreachable == ~OverlapWitness

\* 缺陷 DefectIgnoreTicket 的 SPEC §5 长反例见证（定向配置
\* old_ticket_* / apalache_old_ticket）：第一次 Submit 得票号 1、事件
\* Complete(1,opA) 被接受并经 TryCommit 提交（mem={opA}、任务回 idle）；
\* 再次 Submit 得票号 2（pending）；随后迟到的旧票号 1 事件被缺陷
\* Complete 接受，把新任务置 done 并写入另一载荷 opB（mem≠{payload}），
\* 且 confirmedTicket=1≠jobTicket=2（违反 K4）。正确模型拒绝该旧票事件，
\* 该状态在正确配置下不可达（TLC old_ticket_correct_full 期望 exit 0）。
OldTicketAccepted ==
  \E j \in Jobs :
    ( /\ jobState[j] = "done"
       /\ jobTicket[j] = 2
       /\ confirmedTicket[j] = 1
       /\ jobPayload[j] = sealedPayload[j]
       /\ jobPayload[j] \in Ops
       /\ mem /= {}
       /\ mem /= {jobPayload[j]} )

OldTicketAcceptedUnreachable == ~OldTicketAccepted

============================================================================
