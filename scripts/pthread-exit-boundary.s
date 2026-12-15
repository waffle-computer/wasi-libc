	# Directly exercise the selected boundary with a displaced linear
	# stack and with an unrelated tag that must reach the outer catch.
	.text
	.globaltype __stack_pointer, i32
	.functype __pthread_exit_throw () -> ()
	.functype __wasi_thread_start_call (i32, i32) -> ()
	.tagtype foreign_tag
foreign_tag:

	.type interrupt,@function
interrupt:
	.functype interrupt (i32) -> (i32)
	local.get 0
	if
	throw foreign_tag
	end_if
	global.get __stack_pointer
	i32.const 512
	i32.sub
	global.set __stack_pointer
	call __pthread_exit_throw
	unreachable
	end_function

	.globl check_boundary
	.type check_boundary,@function
check_boundary:
	.functype check_boundary () -> ()
	global.get __stack_pointer
	i32.const interrupt
	i32.const 0
	call __wasi_thread_start_call
	global.get __stack_pointer
	i32.ne
	if
	unreachable
	end_if
	block
	try_table (catch foreign_tag 0)
	i32.const interrupt
	i32.const 1
	call __wasi_thread_start_call
	unreachable
	end_try_table
	end_block
	end_function
