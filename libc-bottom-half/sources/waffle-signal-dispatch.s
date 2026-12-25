	# The exported signal dispatch thunk, pulled into a module only when
	# sigaction() or signal() is linked. Keeping the export in its own object
	# file preserves --gc-sections hygiene for stock WASI and abort()-only
	# binaries.
	#
	# LLVM lets a function that calls nothing and needs at most 128 bytes keep
	# them below the stack pointer without lowering it. The host can run this at
	# a loop check in such a function, so step over those bytes before anything
	# is written. A handler that leaves with siglongjmp needs no restore here:
	# whoever catches the jump sets the pointer to its own frame.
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
	i32.const 128
	i32.sub
	global.set __stack_pointer
	call __waffle_signal_dispatch_impl
	local.get 0
	global.set __stack_pointer
	end_function
