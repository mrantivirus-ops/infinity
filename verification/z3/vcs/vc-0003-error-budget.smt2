; obligation: OB-DIAG-001
; description: Error-budget bound - at most kMaxErrors = 50 error-class entries are ever stored; the error counter is monotone (increments only when an Error/Ice-class entry is appended) and the budget latch stops all further collection once the counter reaches 50 (inductive preservation of 0 <= errors <= 50 with exhausted <-> errors = 50 over one report() transition)
; source: compiler/diagnostics/diagnostics.cpp (DiagnosticEngine::report), compiler/diagnostics/diagnostics.hpp (kMaxErrors = 50)
; logic: QF_LIA
; expect: unsat
; assumptions: Bounded-arithmetic model of the counter transition of report(): error-class means Severity::Error or Severity::Ice (both increment errors_, diagnostics.cpp line 61-63); non-error entries (Note/Warning) may be appended while the budget is not exhausted and do not increment the counter; when budgetExhausted_ is set the early return (line 49-51) makes every transition the identity; the latch is set exactly when the incremented counter reaches >= kMaxErrors (line 65-67), and errors_ can never exceed kMaxErrors, so exhausted <-> errors = 50 at every reachable state. kMaxErrors = 50 is a declared product contract in the header, not a bound introduced for the proof. The VC is the inductive step of the invariant 0 <= errors <= 50; the invariant holds initially (errors = 0, exhausted = false on construction).
(set-logic QF_LIA)
(declare-const errors_before Int)
(declare-const errors_after Int)
(declare-const exhausted_before Bool)
(declare-const exhausted_after Bool)
(declare-const appends_error Bool)
; Invariant before the call (holds initially: errors = 0, exhausted = false).
(assert (<= 0 errors_before))
(assert (<= errors_before 50))
(assert (= exhausted_before (>= errors_before 50)))
; Transition relation of DiagnosticEngine::report:
; exhausted -> early return, state unchanged.
(assert (=> exhausted_before
            (and (= errors_after errors_before)
                 (= exhausted_after exhausted_before))))
; not exhausted, error-class entry appended -> counter + 1, latch set at the bound.
(assert (=> (and (not exhausted_before) appends_error)
            (and (= errors_after (+ errors_before 1))
                 (= exhausted_after (or exhausted_before (>= errors_after 50))))))
; not exhausted, non-error entry appended (or suppressed duplicate) -> counter unchanged.
(assert (=> (and (not exhausted_before) (not appends_error))
            (and (= errors_after errors_before)
                 (= exhausted_after exhausted_before))))
; Negation of the obligation: the invariant is violated after the call.
(assert (not (and (<= 0 errors_after)
                 (<= errors_after 50)
                 (= exhausted_after (>= errors_after 50)))))
(check-sat)
