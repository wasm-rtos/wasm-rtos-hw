;; The program of test/imports: it imports one call of a device interface of
;; the test's own driver and exports run, which calls it.
(module
  (import "wasm-rtos:kernel/demo@1.0.0" "ping" (func $ping (param i32) (result i32)))
  (func (export "run") (param i32) (result i32)
    (call $ping (local.get 0))))
