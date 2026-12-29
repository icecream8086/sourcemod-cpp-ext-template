import Progress.Basic
import Progress.StepLemmas
import Progress.Liveness
import Progress.Examples
import Progress.Counterexamples
import Progress.Axioms
/-!
# `Progress`: conditional liveness over the real `Callbacks` state machine

This library builds an untimed fairness / conditional-liveness layer on top of the
unmodified, imported `smcpp-callbacks-lean` project.  It only adds definitions and
theorems; it does not redefine or modify the callback state machine.

See `README.md` and `RESULTS.md` for the theorem statements, hypotheses, scope and
limits.
-/
