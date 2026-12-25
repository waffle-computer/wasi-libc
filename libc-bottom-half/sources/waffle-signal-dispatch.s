	# The exported signal dispatch thunk, pulled into a module only when
	# sigaction() or signal() is linked. Keeping the export in its own object
	# file preserves --gc-sections hygiene for stock WASI and abort()-only
	# binaries.
	#
	# LLVM lets a function that calls nothing keep its locals below the stack
	# pointer without lowering it. The host can run this at a loop check in
	# such a function, so step over them before anything is written. LLVM
	# compares only the size of the frame with 128, and then moves down to the
	# alignment of the locals. The pointer is a multiple of 16, so for an
	# alignment of 128 that is up to 112 bytes more, and 240 in all. With a
	# larger one the frame is over 128 bytes, and the pointer is lowered.
	#
	# No step is enough for alloca and arrays of variable length in such a
	# function, because LLVM doesn't count them. That code has to be compiled
	# with -Xclang -disable-red-zone.
	#
	# A handler that leaves with siglongjmp needs no restore here: whoever
	# catches the jump sets the pointer to its own frame.
	.text
	.globaltype __stack_pointer, i32
	.functype __waffle_signal_dispatch_impl () -> (i32)
	.hidden __waffle_signal_dispatch_impl
	.export_name __waffle_signal_dispatch, __waffle_signal_dispatch
	.no_dead_strip __waffle_signal_dispatch
	.globl __waffle_signal_dispatch
	.type __waffle_signal_dispatch,@function
__waffle_signal_dispatch:
	.functype __waffle_signal_dispatch () -> (i32)
	.local i32
	global.get __stack_pointer
	local.tee 0
	i32.const 240
	i32.sub
	global.set __stack_pointer
	call __waffle_signal_dispatch_impl
	local.get 0
	global.set __stack_pointer
	end_function
