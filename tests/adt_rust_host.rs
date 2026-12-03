// SPDX-License-Identifier: MIT
//
// Host build of rust/src/adt.rs for tests/adt_rust_test.c (run_host_tests.sh
// compiles this as a static library for the build machine). It pulls in only
// the ADT module: the C test supplies adt_get_size() and the trees.
#![deny(unsafe_op_in_unsafe_fn)]
#![allow(dead_code)]

#[allow(non_camel_case_types)]
type c_size_t = usize;

#[path = "../rust/src/adt.rs"]
pub mod adt;
