;; No read: the object is made, and the port refused when attached (-WM_EINVAL).
(module
  (func (export "configure") (param i32 i32) (result i32) (i32.const 0))
  (func (export "write") (param i32 i32) (result i32) (i32.const 0)))
