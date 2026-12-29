---------------------------- MODULE Handles ----------------------------
(***************************************************************************)
(* 世代句柄与回合 epoch 协议的形式模型（PlusCal -> TLA+）。                 *)
(* 规格来源：formal/handles/SPEC.md（下称 SPEC）。                          *)
(* 工具：pcal.trans 1.11（翻译）；TLC 2.19（显式状态穷尽）；                *)
(*       Apalache 0.63.0（有界符号检查，长度界见 RESULTS.md）。             *)
(*                                                                         *)
(* 范围与抽象（对应 SPEC §2–§4）：                                          *)
(*   - 所有操作由主线程串行执行。模型只有一个 PlusCal 进程，通过 `either`   *)
(*     在任意一步选择一个操作（含任意槽/代/epoch/操作标签），因此覆盖全部   *)
(*     有限交错；没有公平性假设（无 FAIR/SF/WF），不证明活性。              *)
(*   - 有限实例常量：Slots / Ops / MaxGen / MaxEpoch。Gens = 1..MaxGen，    *)
(*     Epochs = 0..MaxEpoch。代次/epoch 是有界 Nat；达到 MaxGen 后 Bind     *)
(*     是无效调用，达到 MaxEpoch 后 NewEpoch 是无效调用（fail-closed 的     *)
(*     有界截断）。SPEC 的任意 Nat 在有限模型中不展开；g=0 哨兵与越界      *)
(*     g>MaxGen 的 token 不在 with 的选择域内（见 RESULTS/README 限制）。   *)
(*   - 域状态 mem[s] 抽象为该槽已提交过的操作标签集合（Commit(op,m) =      *)
(*     m ∪ {op}，纯函数、有限值域）。Detach/Bind/NewEpoch 不修改 mem。      *)
(*   - 验证/参考幽灵量（不参与任何业务守卫）：                              *)
(*       memRef[s]    只按 SPEC 有效 TryUse 规则与 mem 同步更新；用于检查  *)
(*                    “mem 只由有效 TryUse 改变”（缺陷分支只改 mem，不改   *)
(*                    memRef）。                                             *)
(*       shadowLive[s] 参考存活表；只按 SPEC 有效 Bind/Detach 规则更新；    *)
(*                    DefectStaleDetach 只改 live，不改 shadowLive。        *)
(*       retired[s][g][e]  曾有效、后来失效的句柄 (s,g,e) 的失效记录；      *)
(*                    在成功 Detach（含缺陷迟到 Detach）与成功的 NewEpoch   *)
(*                    时把当时刻有效的句柄置 TRUE。                         *)
(*       everValid[s][g][e] 曾在某状态有效过的句柄；Bind 成功时标记新句柄  *)
(*                    (s, gen+1, epoch)，NewEpoch 成功时标记每个 live 槽在  *)
(*                    新 epoch 的当前句柄 (s, gen, epoch+1)。               *)
(*                    HistoryAccounting: retired[s][g][e] 当且仅当          *)
(*                    everValid[s][g][e] 且当前不再 Valid。                 *)
(*                                                                         *)
(* 变量（SPEC §2）：                                                        *)
(*   live[s]      槽位当前是否有存活对象（初始 FALSE）                      *)
(*   gen[s]       槽位当前/最后世代（初始 0；仅 Bind 成功时 +1）            *)
(*   epoch        当前回合/地图代次（初始 0；仅 NewEpoch 成功时 +1）        *)
(*   mem[s]       抽象领域状态，见上                                        *)
(*   lastWrite    幽灵量：none（[slot|->"",gen|->0,epoch|->0]）或最近一次   *)
(*                成功 TryUse 提交的句柄 [slot|->s,gen|->g,epoch|->e]；     *)
(*                Bind/Detach/NewEpoch 成功时清为 none。                    *)
(*                                                                         *)
(* 操作（SPEC §3）：                                                        *)
(*   Bind(s)            仅当 live[s]=FALSE 且 gen[s]<MaxGen：gen+1、        *)
(*                      live:=TRUE、清 lastWrite；否则显式 skip。           *)
(*   Detach(s,g)        仅当 live[s] 且 gen[s]=g：live:=FALSE（gen 保留）、 *)
(*                      清 lastWrite；否则显式 skip。                       *)
(*   NewEpoch()         仅当 epoch<MaxEpoch：epoch+1、清 lastWrite；否则    *)
(*                      显式 skip；不清 gen/live/mem。                      *)
(*   TryUse(s,g,e,op)   仅当 Valid(s,g,e)：mem[s]:=Commit(op,mem[s])、       *)
(*                      lastWrite:={s,g,e}；否则显式 skip（不改任何变量）。 *)
(*   HandleOf(s)        纯读（不写成改变状态的迁移）：live[s] 时返回         *)
(*                      {slot=s,gen=gen[s],epoch=epoch}，否则失败；其有效   *)
(*                      性由 H1_HandleOfValid 检查（live ⇒ Valid）。         *)
(*                                                                         *)
(* 缺陷开关（全部默认 FALSE；正确 cfg 显式置 FALSE）：                      *)
(*   DefectNoGenCheck    TryUse 跳过 gen[s]=g 与 g>0 守卫，仍保留 live 与   *)
(*                       epoch 守卫：live[s] ∧ epoch=e 即写入。              *)
(*   DefectNoEpochCheck  TryUse 跳过 epoch=e 守卫，仍保留 live、gen 与      *)
(*                       g>0 守卫：live[s] ∧ gen[s]=g ∧ g>0 即写入。         *)
(*   DefectStaleDetach   Detach 在 live[s] 且 gen[s]≠g 时跳过代次归属检查， *)
(*                       错误/旧代 g 直接置 live[s]:=FALSE 并清 lastWrite，  *)
(*                       从而误杀新绑定；shadowLive 不变。                    *)
(* 缺陷分支只破坏实际状态（mem/lastWrite/live）与其参考量，绝不改 memRef / *)
(* shadowLive / everValid / retired 的参考规则。                            *)
(*                                                                         *)
(* PlusCal 源码在下；其后的 BEGIN/END TRANSLATION 注释标记之间由           *)
(* pcal.trans 生成（为避免干扰 pcal 定位，此处不写标记原文）。Apalache 需要 *)
(* 在 VARIABLES 前需要 `@type` 注释；重新翻译后应恢复（见 README.md）。  *)
(***************************************************************************)
EXTENDS Naturals, FiniteSets

CONSTANTS
  \* @type: Set(Str);
  Slots,
  \* @type: Set(Int);
  Ops,
  \* @type: Int;
  MaxGen,
  \* @type: Int;
  MaxEpoch,
  \* @type: Bool;
  DefectNoGenCheck,
  \* @type: Bool;
  DefectNoEpochCheck,
  \* @type: Bool;
  DefectStaleDetach

Gens == 1..MaxGen
Epochs == 0..MaxEpoch

\* lastWrite = none 的规范表示（slot 为空串、gen=0、epoch=0）。
NoneHandle == [slot |-> "", gen |-> 0, epoch |-> 0]

\* 纯提交函数 commit(op, m)：把操作标签加入该槽的抽象领域状态。
Commit(op, m) == m \union {op}

(*--algorithm Handles
variables
  live = [s \in Slots |-> FALSE];
  gen = [s \in Slots |-> 0];
  epoch = 0;
  mem = [s \in Slots |-> {}];
  lastWrite = NoneHandle;
  memRef = [s \in Slots |-> {}];
  shadowLive = [s \in Slots |-> FALSE];
  retired = [s \in Slots |-> [g \in Gens |-> [e \in Epochs |-> FALSE]]];
  everValid = [s \in Slots |-> [g \in Gens |-> [e \in Epochs |-> FALSE]]];

begin
  Loop:
  while TRUE do
    either
      \* ---- SPEC §3.1 Bind(s)：仅在空槽且 gen<MaxGen 时绑定新一代 --------
      with s \in Slots do
        if (live[s] = FALSE) /\ (gen[s] < MaxGen) then
          \* 新句柄 (s, gen[s]+1, epoch) 自本状态起有效；随后 gen 严格 +1。
          everValid[s][gen[s] + 1][epoch] := TRUE;
          gen[s] := gen[s] + 1;
          live[s] := TRUE;
          shadowLive[s] := TRUE;
          lastWrite := NoneHandle;
        else
          \* live[s]=TRUE（不覆盖存活槽）或 gen 耗尽：整个状态不变。
          skip;
        end if;
      end with;
    or
      \* ---- SPEC §3.2 Detach(s,g)：仅当前 live 且 gen=g 才销毁 -----------
      with s \in Slots, g \in Gens do
        if live[s] /\ (gen[s] = g) then
          \* 当前有效句柄 (s,g,epoch) 自此失效并永久退休；gen 保留。
          retired[s][g][epoch] := TRUE;
          live[s] := FALSE;
          shadowLive[s] := FALSE;
          lastWrite := NoneHandle;
        elsif DefectStaleDetach /\ live[s] /\ (gen[s] /= g) then
          \* DEFECT：跳过 g 归属检查；迟到/错误 g 误杀当前 live 绑定。
          \* 当前有效句柄 (s,gen[s],epoch) 实际失效，故照常记入 retired；
          \* shadowLive 保持 TRUE（参考表认为槽仍应存活）。
          retired[s][gen[s]][epoch] := TRUE;
          live[s] := FALSE;
          lastWrite := NoneHandle;
        else
          \* 空槽、重复/旧代/错误代 Detach：整个状态不变。
          skip;
        end if;
      end with;
    or
      \* ---- SPEC §3.3 NewEpoch()：推进回合，清 lastWrite，其余不变 ------
      if epoch < MaxEpoch then
        \* 每个 live 槽的新 epoch 当前句柄开始有效；旧 epoch 当前句柄退休。
        everValid := [s \in Slots |->
          IF live[s]
          THEN [everValid[s] EXCEPT ![gen[s]][epoch + 1] = TRUE]
          ELSE everValid[s]];
        retired := [s \in Slots |->
          IF live[s]
          THEN [retired[s] EXCEPT ![gen[s]][epoch] = TRUE]
          ELSE retired[s]];
        epoch := epoch + 1;
        lastWrite := NoneHandle;
      else
        \* epoch 耗尽：整个状态不变（含 lastWrite）。
        skip;
      end if;
    or
      \* ---- SPEC §3.4 TryUse(s,g,e,op)：仅在 Valid 时提交，否则跳过 ------
      with s \in Slots, g \in Gens, e \in Epochs, op \in Ops do
        if live[s]
           /\ (DefectNoGenCheck \/ ((gen[s] = g) /\ (g > 0)))
           /\ (DefectNoEpochCheck \/ (epoch = e))
        then
          \* 实际提交：改 mem 与 lastWrite。
          mem[s] := Commit(op, mem[s]);
          lastWrite := [slot |-> s, gen |-> g, epoch |-> e];
          \* 参考域状态只在真正的 SPEC Valid 成立时同步提交；缺陷分支不改。
          if live[s] /\ (gen[s] = g) /\ (g > 0) /\ (epoch = e) then
            memRef[s] := Commit(op, memRef[s]);
          else
            skip;
          end if;
        else
          \* 无效调用（空槽/错代/错 epoch/已失效/迟到）：整个状态不变。
          skip;
        end if;
      end with;
    end either;
  end while;
end algorithm; *)

\* BEGIN TRANSLATION
VARIABLES
  \* @type: Str -> Bool;
  live,
  \* @type: Str -> Int;
  gen,
  \* @type: Int;
  epoch,
  \* @type: Str -> Set(Int);
  mem,
  \* @type: {slot: Str, gen: Int, epoch: Int};
  lastWrite,
  \* @type: Str -> Set(Int);
  memRef,
  \* @type: Str -> Bool;
  shadowLive,
  \* @type: Str -> Int -> Int -> Bool;
  retired,
  \* @type: Str -> Int -> Int -> Bool;
  everValid

vars == << live, gen, epoch, mem, lastWrite, memRef, shadowLive, retired,
           everValid >>

Init == (* Global variables *)
        /\ live = [s \in Slots |-> FALSE]
        /\ gen = [s \in Slots |-> 0]
        /\ epoch = 0
        /\ mem = [s \in Slots |-> {}]
        /\ lastWrite = NoneHandle
        /\ memRef = [s \in Slots |-> {}]
        /\ shadowLive = [s \in Slots |-> FALSE]
        /\ retired = [s \in Slots |-> [g \in Gens |-> [e \in Epochs |-> FALSE]]]
        /\ everValid = [s \in Slots |-> [g \in Gens |-> [e \in Epochs |-> FALSE]]]

Next == \/ /\ \E s \in Slots:
                IF (live[s] = FALSE) /\ (gen[s] < MaxGen)
                   THEN /\ everValid' = [everValid EXCEPT ![s][gen[s] + 1][epoch] = TRUE]
                        /\ gen' = [gen EXCEPT ![s] = gen[s] + 1]
                        /\ live' = [live EXCEPT ![s] = TRUE]
                        /\ shadowLive' = [shadowLive EXCEPT ![s] = TRUE]
                        /\ lastWrite' = NoneHandle
                   ELSE /\ TRUE
                        /\ UNCHANGED << live, gen, lastWrite, shadowLive,
                                        everValid >>
           /\ UNCHANGED <<epoch, mem, memRef, retired>>
        \/ /\ \E s \in Slots:
                \E g \in Gens:
                  IF live[s] /\ (gen[s] = g)
                     THEN /\ retired' = [retired EXCEPT ![s][g][epoch] = TRUE]
                          /\ live' = [live EXCEPT ![s] = FALSE]
                          /\ shadowLive' = [shadowLive EXCEPT ![s] = FALSE]
                          /\ lastWrite' = NoneHandle
                     ELSE /\ IF DefectStaleDetach /\ live[s] /\ (gen[s] /= g)
                                THEN /\ retired' = [retired EXCEPT ![s][gen[s]][epoch] = TRUE]
                                     /\ live' = [live EXCEPT ![s] = FALSE]
                                     /\ lastWrite' = NoneHandle
                                ELSE /\ TRUE
                                     /\ UNCHANGED << live, lastWrite,
                                                     retired >>
                          /\ UNCHANGED shadowLive
           /\ UNCHANGED <<gen, epoch, mem, memRef, everValid>>
        \/ /\ IF epoch < MaxEpoch
                 THEN /\ everValid' =            [s \in Slots |->
                                      IF live[s]
                                      THEN [everValid[s] EXCEPT ![gen[s]][epoch + 1] = TRUE]
                                      ELSE everValid[s]]
                      /\ retired' =          [s \in Slots |->
                                    IF live[s]
                                    THEN [retired[s] EXCEPT ![gen[s]][epoch] = TRUE]
                                    ELSE retired[s]]
                      /\ epoch' = epoch + 1
                      /\ lastWrite' = NoneHandle
                 ELSE /\ TRUE
                      /\ UNCHANGED << epoch, lastWrite, retired, everValid >>
           /\ UNCHANGED <<live, gen, mem, memRef, shadowLive>>
        \/ /\ \E s \in Slots:
                \E g \in Gens:
                  \E e \in Epochs:
                    \E op \in Ops:
                      IF live[s]
                         /\ (DefectNoGenCheck \/ ((gen[s] = g) /\ (g > 0)))
                         /\ (DefectNoEpochCheck \/ (epoch = e))
                         THEN /\ mem' = [mem EXCEPT ![s] = Commit(op, mem[s])]
                              /\ lastWrite' = [slot |-> s, gen |-> g, epoch |-> e]
                              /\ IF live[s] /\ (gen[s] = g) /\ (g > 0) /\ (epoch = e)
                                    THEN /\ memRef' = [memRef EXCEPT ![s] = Commit(op, memRef[s])]
                                    ELSE /\ TRUE
                                         /\ UNCHANGED memRef
                         ELSE /\ TRUE
                              /\ UNCHANGED << mem, lastWrite, memRef >>
           /\ UNCHANGED <<live, gen, epoch, shadowLive, retired, everValid>>

Spec == Init /\ [][Next]_vars

\* END TRANSLATION

(***************************************************************************)
(* 安全不变量（SPEC §4 H1–H9）。所有 Hi 都是状态谓词，Safety 为合取。      *)
(* 不可由纯状态谓词表达的迁移级性质（Bind 只在 live=FALSE 时递增 gen、     *)
(* Detach 只在匹配时清 live、NewEpoch 只 +1、无效调用走显式 skip 等）由     *)
(* 动作守卫/动作体直接编码；详细映射见 RESULTS.md 的 H1–H9 对照表。         *)
(***************************************************************************)

\* 有效谓词（SPEC §2）：live[s] ∧ gen[s]=g ∧ g>0 ∧ epoch=e。
Valid(s, g, e) ==
  live[s] /\ (gen[s] = g) /\ (g > 0) /\ (epoch = e)

\* 纯读 HandleOf(s) 返回的句柄（live 时的签发值）。
HandleOf(s) ==
  [slot |-> s, gen |-> gen[s], epoch |-> epoch]

\* 基本范围：gen ∈ 0..MaxGen，epoch ∈ 0..MaxEpoch，mem/memRef ⊆ Ops。
StateRanges ==
  /\ \A s \in Slots : gen[s] \in 0..MaxGen
  /\ epoch \in Epochs
  /\ \A s \in Slots : mem[s] \subseteq Ops
  /\ \A s \in Slots : memRef[s] \subseteq Ops

\* H1/H2 当前有效与签发有效：live 槽的当前句柄 HandleOf(s) 满足 Valid
\* （特别地 gen[s]>0）；空槽无有效句柄（由 Valid 的 live 合取直接给出）。
H1_HandleOfValid ==
  \A s \in Slots :
    live[s] => Valid(s, gen[s], epoch)

\* H3 无效使用无副作用（领域状态部分）：mem 与只按有效提交更新的参考量
\* memRef 恒等；因此域状态的任何改变都只能来自 Valid 的 TryUse。缺陷
\* DefectNoGenCheck / DefectNoEpochCheck 的写入体只改 mem，不改 memRef。
H3_MemOnlyValidWrites ==
  \A s \in Slots : mem[s] = memRef[s]

\* H4 世代单调/不回退的状态见证：live 槽 gen>0（再次见 H1），且任何曾有效
\* 的句柄代次 g 都不超过该槽当前 gen[s]。gen 只由 Bind 成功时 +1，其他
\* 动作不改 gen，因此单调性由动作体保证，这里检查其高水位后果。
H4_GenerationMonotone ==
  /\ \A s \in Slots : live[s] => (gen[s] > 0)
  /\ \A s \in Slots, g \in Gens, e \in Epochs :
       everValid[s][g][e] => (g <= gen[s])

\* H5 Detach 精确的状态后果：实际 live 表与按 SPEC 有效 Bind/Detach 规则
\* 维护的参考表 shadowLive 一致（旧/错代 Detach 不得改变实际存活状态）。
\* 正确模型中 Detach 只在 live∧gen=g 时清 live；DefectStaleDetach 破坏之。
H5_DetachExact ==
  \A s \in Slots : live[s] = shadowLive[s]

\* H6/H8 历史记账：曾有效句柄当前不再 Valid 当且仅当它已退休；退休句柄
\* 一定曾有效。Bind 若覆盖 live 槽，旧有效句柄会失效却未退休，违反此式；
\* 句柄“复活”（退休后再次 Valid）会同时违反本式与 H8。
H6_HistoryAccounted ==
  \A s \in Slots, g \in Gens, e \in Epochs :
    retired[s][g][e] <=> (everValid[s][g][e] /\ ~Valid(s, g, e))

\* H7 epoch 单调/跨回合隔离的状态见证：epoch 在界内；任何曾有效句柄的
\* epoch 不超过当前 epoch。旧 epoch 句柄的拒绝由 Valid 的 epoch=e 合取与
\* TryUse 守卫直接编码；DefectNoEpochCheck 配置会留下旧 epoch 的 lastWrite。
H7_EpochIsolation ==
  /\ epoch \in Epochs
  /\ \A s \in Slots, g \in Gens, e \in Epochs :
       everValid[s][g][e] => (e <= epoch)

\* H8 失效永久：任何退休句柄在任何后续可达状态都不再满足 Valid（旧句柄
\* 不因槽位复用/回合推进/回绕而复活；本模型不含整数回绕）。
H8_InvalidationPermanent ==
  \A s \in Slots, g \in Gens, e \in Epochs :
    retired[s][g][e] => ~Valid(s, g, e)

\* H9 迟到提交可审计：lastWrite 为 none，或为一个当前 Valid 的句柄
\* （slot 在 Slots、gen/epoch 在界内、live/gen 匹配且 epoch 为当前）。
H9_WriterCurrent ==
  (lastWrite = NoneHandle)
  \/ ( /\ lastWrite.slot \in Slots
       /\ lastWrite.gen \in Gens
       /\ lastWrite.epoch \in Epochs
       /\ Valid(lastWrite.slot, lastWrite.gen, lastWrite.epoch) )

\* 全部正确配置需检查的不变量合取。
Safety ==
  /\ StateRanges
  /\ H1_HandleOfValid
  /\ H3_MemOnlyValidWrites
  /\ H4_GenerationMonotone
  /\ H5_DetachExact
  /\ H6_HistoryAccounted
  /\ H7_EpochIsolation
  /\ H8_InvalidationPermanent
  /\ H9_WriterCurrent

\* Apalache 专用等价包装：布尔等价与 Safety 语义完全相同，但只生成 1 个
\* VC（避免 Apalache 把顶层合取拆成多个 VC 逐状态查询）。TLC 仍直接检查
\* Safety，不检查本包装。
ApalacheSafety == (Safety <=> TRUE)

\* 诊断用不变量（不在 Safety 中；不改变 Init/Next/Safety）。仅在缺陷配置上
\* 定向获得“旧代/旧 epoch 迟到写入”的反例；正确模型中由 H9/Valid 蕴含恒真。
\* NoOldGenWrite：若 lastWrite 指向槽 s 且非 none，则其 gen 不低于 gen[s]。
\* （DefectNoGenCheck 下要求 gen[s]=g 的守卫被跳过，旧代 g<gen[s] 可写入。）
NoOldGenWrite ==
  \A s \in Slots :
    (lastWrite.slot = s) =>
      ((lastWrite.gen = 0) \/ (lastWrite.gen >= gen[s]))

\* NoOldEpochWrite：若 lastWrite 非 none，则其 epoch 不低于当前 epoch。
\* （DefectNoEpochCheck 下旧 epoch e<epoch 的迟到结果可写入。）
NoOldEpochWrite ==
  (lastWrite.gen = 0) \/ (lastWrite.epoch >= epoch)

============================================================================
