;; read takes two parameters: refused (-WM_EUNLINKABLE, an export of another type).
(module
  (func (export "configure") (param i32 i32) (result i32) (i32.const 0))
  (func (export "write") (param i32 i32) (result i32) (i32.const 0))
  (func (export "read") (param i32 i32) (result i32) (i32.const 0)))
