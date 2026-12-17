;; A display port as a .wasm module (an object of kind hw_display_port): one display of 4 x 2 pixels in RGB565, its
;; frame of 16 bytes at 0 in its memory. It has no fill, so the library fills with rows of write. Its methods take
;; bytes (decision 69), so it exports cabi_realloc; the area it hands out starts at 1024.
(module
  (memory (export "memory") 1)
  (global $top (mut i32) (i32.const 1024))
  (global $flushes (mut i32) (i32.const 0))
  (func (export "cabi_realloc") (param $old i32) (param $old_size i32) (param $align i32) (param $size i32)
        (result i32) (local $at i32)
    (local.set $at (global.get $top))
    (global.set $top (i32.add (global.get $top) (local.get $size)))
    (local.get $at))
  ;; write(display, x, y, width, height, format, pixels): each row of pixels into the frame, 8 bytes a row.
  (func (export "write") (param $display i32) (param $x i32) (param $y i32) (param $width i32) (param $height i32)
        (param $format i32) (param $at i32) (param $size i32) (result i32) (local $row i32)
    (block $done
      (loop $rows
        (br_if $done (i32.ge_u (local.get $row) (local.get $height)))
        (memory.copy
          (i32.add (i32.mul (i32.add (local.get $y) (local.get $row)) (i32.const 8))
                   (i32.mul (local.get $x) (i32.const 2)))
          (i32.add (local.get $at) (i32.mul (local.get $row) (i32.mul (local.get $width) (i32.const 2))))
          (i32.mul (local.get $width) (i32.const 2)))
        (local.set $row (i32.add (local.get $row) (i32.const 1)))
        (br $rows)))
    (i32.const 0))
  ;; flush(display): how many flushes so far, kept at 16.
  (func (export "flush") (param $display i32) (result i32)
    (global.set $flushes (i32.add (global.get $flushes) (i32.const 1)))
    (i32.store (i32.const 16) (global.get $flushes))
    (i32.const 0))
  ;; set_brightness(display, level): past 200 refused (-WM_EINVAL), else kept at 20.
  (func (export "set_brightness") (param $display i32) (param $level i32) (result i32)
    (if (i32.gt_u (local.get $level) (i32.const 200)) (then (return (i32.const -2))))
    (i32.store (i32.const 20) (local.get $level))
    (i32.const 0)))
