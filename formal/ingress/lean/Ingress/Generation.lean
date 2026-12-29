import Ingress.Preservation

/-!
# `InstallGeneration` 单调、严格递增与 token 新鲜性

* 每个动作只会保持 `gen` 或把它加一（仅安装事务在通过全部前置检查、真正开始调用
  provider 时消耗一个代次）；卸载/订阅/投递/排空从不改写 `gen`。
* 因而沿任意有限执行 `gen` 单调不减；任意两次成功安装（按时间先后）得到的 token 的
  `install` 代次严格递增，所以 token 永不复用，旧 token 不会等于更新的安装 token。
* 安装成功发布的 token 的 `install = s.gen + 1 = 新状态.gen`；安装失败但回滚成功只消耗
  代次、不发布记录；回滚失败写入的 Quarantined 记录也带本次新代次（仍 > 旧 token）。
-/

namespace Ingress

theorem installExec_gen_cases (s : State) (req : InstallReq) (plan : List Group)
    (iok uok : Nat → Bool) :
    (installExec s req plan iok uok).2.gen = s.gen ∨
    (installExec s req plan iok uok).2.gen = s.gen + 1 := by
  by_cases hpt : req.point = 0
  · rw [installExec_invalid_point s req plan iok uok hpt]; left; rfl
  by_cases hses : req.session = 0
  · rw [installExec_invalid_session s req plan iok uok hpt hses]; left; rfl
  by_cases hcap : req.caps = []
  · rw [installExec_invalid_caps_empty s req plan iok uok hpt hses hcap]; left; rfl
  by_cases hbad : req.caps.any (fun c => !c.wf) = true
  · rw [installExec_invalid_caps_wf s req plan iok uok hpt hses hcap hbad]; left; rfl
  have hbadf : req.caps.any (fun c => !c.wf) = false := by
    cases h' : req.caps.any (fun c => !c.wf) <;> simp_all
  have hwf : req.caps.all Cap.wf = true := wf_of_any_false hbadf
  cases hhook : s.hooks req.point with
  | some r0 =>
      rw [installExec_conflict_existing s req plan iok uok hpt hses hcap hbadf hhook]
      left; rfl
  | none =>
      cases hreq : reqError s.env req.caps.dedup with
      | some e =>
          rw [installExec_cap_error s req plan iok uok hpt hses hcap hbadf hhook hreq]
          left; rfl
      | none =>
          by_cases hpcheck : planCheck s.env req.caps.dedup plan = true
          · by_cases hgen : s.gen ≥ s.maxGen
            · rw [installExec_gen_exhausted s req plan iok uok hpt hses hcap hbadf hhook
                hpcheck hreq hgen]
              left; rfl
            by_cases hrun : (runInstalls iok plan).2 = true
            · rw [installExec_ok s req plan iok uok hpt hses hcap hwf hhook hpcheck hreq
                hgen hrun]
              right; rfl
            · have hrf : (runInstalls iok plan).2 = false := by
                cases h' : (runInstalls iok plan).2 <;> simp_all
              by_cases hroll : (runInstalls iok plan).1.all (fun g => uok g.pid) = true
              · rw [installExec_provider_error s req plan iok uok hpt hses hcap hbadf hhook
                  hpcheck hreq hgen hrf hroll]
                right; rfl
              · have hrollf : (runInstalls iok plan).1.all (fun g => uok g.pid) = false := by
                  cases h' : (runInstalls iok plan).1.all (fun g => uok g.pid) <;> simp_all
                rw [installExec_quarantine s req plan iok uok hpt hses hcap hbadf hhook
                  hpcheck hreq hgen hrf hrollf]
                right; rfl
          · have hpcf : planCheck s.env req.caps.dedup plan = false := by
              cases h' : planCheck s.env req.caps.dedup plan <;> simp_all
            rw [installExec_invalid_plan s req plan iok uok hpt hses hcap hbadf hhook hreq hpcf]
            left; rfl

theorem uninstallExec_gen (s : State) (tok : Token) (uok : Nat → Bool) :
    (uninstallExec s tok uok).2.gen = s.gen := by
  unfold uninstallExec
  repeat (first | split | rfl | simp [uninstallRemovedState, uninstallQuarantineState])

theorem subscribeExec_gen (s : State) (tok : Token) (cap : Cap) (h : Option Nat) :
    (subscribeExec s tok cap h).2.gen = s.gen := by
  unfold subscribeExec
  repeat (first | split | rfl | simp [subscribeState])

theorem unsubscribeExec_gen (s : State) (tok : Token) (h : Option Nat) :
    (unsubscribeExec s tok h).2.gen = s.gen := by
  unfold unsubscribeExec
  repeat (first | split | rfl | simp [unsubscribeState])

theorem emitExec_gen (s : State) (ev : Event) (reply : Nat → Reply) :
    (emitExec s ev reply).2.gen = s.gen := by
  rw [emitExec_state]

theorem postExec_gen (s : State) (ev : Event) :
    (postExec s ev).2.gen = s.gen := by
  unfold postExec
  repeat (first | split | rfl | simp [postState])

theorem step_gen_cases (s : State) (a : Act) :
    (step s a).gen = s.gen ∨ (step s a).gen = s.gen + 1 := by
  cases a with
  | install req plan iok uok => exact installExec_gen_cases s req plan iok uok
  | uninstall tok uok =>
      left
      exact uninstallExec_gen s tok uok
  | subscribe tok cap handler =>
      left
      exact subscribeExec_gen s tok cap handler
  | unsubscribe tok handler =>
      left
      exact unsubscribeExec_gen s tok handler
  | emit ev reply =>
      left
      exact emitExec_gen s ev reply
  | post ev =>
      left
      exact postExec_gen s ev
  | drain maxEvents reply =>
      left
      exact drainExec_gen s maxEvents reply
  | reentrant cmd =>
      left
      rfl

theorem step_gen_mono (s : State) (a : Act) : s.gen ≤ (step s a).gen := by
  rcases step_gen_cases s a with h | h <;> omega

theorem mtr_gen_mono {s t : State} {acts : List Act} (h : lts.MTr s acts t) :
    s.gen ≤ t.gen := by
  induction h with
  | refl => exact Nat.le_refl _
  | @stepL s1 μ s2 μs s3 htr _ ih =>
      have hstep : s1.gen ≤ s2.gen := by
        have hs2 : s2 = step s1 μ := htr
        rw [hs2]
        exact step_gen_mono s1 μ
      exact Nat.le_trans hstep ih

/-- 从某状态沿任意有限执行到达的状态，其 `gen` 不小于起点。 -/
theorem run_gen_mono (s : State) (acts : List Act) : s.gen ≤ (run s acts).gen :=
  mtr_gen_mono (mtr_run s acts)

/-- 一次成功的安装所消耗/发布的代次恰为 `s.gen + 1`，且新状态 `gen` 等于它。 -/
theorem installExec_ok_gen {s : State} {req : InstallReq} {plan : List Group}
    {iok uok : Nat → Bool} {tok : Token} {res : State}
    (h : installExec s req plan iok uok = (.ok tok, res)) :
    tok.install = s.gen + 1 ∧ res.gen = s.gen + 1 := by
  have hs := installExec_ok_spec s req plan iok uok h
  obtain ⟨_, _, _, _, _, _, _, _, _, htok, hres⟩ := hs
  subst htok
  subst hres
  exact ⟨rfl, rfl⟩

/-- 两次按时间先后成功安装（中间可夹任意有限执行）得到的 token 代次严格递增。 -/
theorem successive_install_gens_strict {s s1 s2 : State} {acts : List Act}
    {req1 : InstallReq} {plan1 : List Group} {iok1 uok1 : Nat → Bool} {tok1 : Token}
    {req2 : InstallReq} {plan2 : List Group} {iok2 uok2 : Nat → Bool} {tok2 : Token}
    {res2 : State}
    (h1 : installExec s req1 plan1 iok1 uok1 = (.ok tok1, s1))
    (hrun : run s1 acts = s2)
    (h2 : installExec s2 req2 plan2 iok2 uok2 = (.ok tok2, res2)) :
    tok1.install < tok2.install := by
  have hg1 := installExec_ok_gen h1
  have hg2 := installExec_ok_gen h2
  have hmono : s1.gen ≤ s2.gen := by
    rw [← hrun]
    exact run_gen_mono s1 acts
  omega

/-- 稳定 token 边界：若一条记录当前位于 `tok.point` 且其 token 与 `tok` 不同（例如更晚的
安装代次），则 `Uninstall(tok)` 必返回 `NotFound` 且状态恒等。这是“旧 token 不拆新装”
的通用一步形式（不依赖历史）。 -/
theorem uninstall_stale_by_token_ne {s : State} {tok : Token} {uok : Nat → Bool}
    (hv : tok.valid = true) {r : Record} (hh : s.hooks tok.point = some r)
    (hne : r.token ≠ tok) :
    uninstallExec s tok uok = (.err .notFound, s) :=
  uninstallExec_mismatch s tok uok hv hh hne

end Ingress
