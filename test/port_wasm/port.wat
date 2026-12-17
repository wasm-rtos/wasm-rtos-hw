;; A gpio port as a .wasm module (an object of kind hw_gpio_port, wm_object_wasm): levels and modes kept in its memory, one byte a pin.
(module
  (memory 1)
  ;; configure(pin, flags): kept at 256 + pin; pins past 255 refused.
  (func (export "configure") (param $pin i32) (param $flags i32) (result i32)
    (if (i32.gt_u (local.get $pin) (i32.const 255)) (then (return (i32.const -2))))
    (i32.store8 offset=256 (local.get $pin) (local.get $flags))
    ;; An output that starts high (HW_GPIO_OUTPUT 0x01 | HW_GPIO_INIT_HIGH 0x20) is driven high here.
    (if (i32.eq (i32.and (local.get $flags) (i32.const 0x21)) (i32.const 0x21))
      (then (i32.store8 (local.get $pin) (i32.const 1))))
    (i32.const 0))
  (func (export "write") (param $pin i32) (param $level i32) (result i32)
    (if (i32.gt_u (local.get $pin) (i32.const 255)) (then (return (i32.const -2))))
    (i32.store8 (local.get $pin) (local.get $level))
    (i32.const 0))
  (func (export "read") (param $pin i32) (result i32)
    (if (i32.gt_u (local.get $pin) (i32.const 255)) (then (return (i32.const -2))))
    (i32.load8_u (local.get $pin))))
