	# Wasmtime's CLI has no wasi.thread-spawn service. Switch to the actual
	# secondary entry after pthread_create publishes its handle, and restore
	# the test caller's globals only if the secondary returns normally.
	.text
	.globaltype __stack_pointer, i32
	.globaltype __tls_base, i32
	.functype wasi_thread_start (i32, i32) -> ()
	.globl enter_thread
	.type enter_thread,@function
enter_thread:
	.functype enter_thread (i32, i32) -> ()
	global.get __stack_pointer
	global.get __tls_base
	local.get 0
	local.get 1
	call wasi_thread_start
	global.set __tls_base
	global.set __stack_pointer
	end_function
