	.text
	.globaltype __stack_pointer, i32
	.functype __pthread_exit_begin (i32) -> ()
	.tagtype __pthread_exit_tag
__pthread_exit_tag:

	.hidden __pthread_exit_throw
	.globl __pthread_exit_throw
	.type __pthread_exit_throw,@function
__pthread_exit_throw:
	.functype __pthread_exit_throw () -> ()
	throw __pthread_exit_tag
	end_function

	# Override the plain start call only when pthread_exit pulls in this
	# member. A distinct, local tag leaves longjmp and foreign throws alone.
	.hidden __wasi_thread_start_call
	.globl __wasi_thread_start_call
	.type __wasi_thread_start_call,@function
__wasi_thread_start_call:
	.functype __wasi_thread_start_call (i32, i32) -> ()
	.local i32
	global.get __stack_pointer
	local.set 2
	block
	try_table (catch __pthread_exit_tag 0)
	local.get 1
	local.get 0
	call_indirect (i32) -> (i32)
	call __pthread_exit_begin
	return
	end_try_table
	end_block
	# Wasm unwound the call stack, but the linear stack still points
	# into the abandoned C frames.
	local.get 2
	global.set __stack_pointer
	end_function
