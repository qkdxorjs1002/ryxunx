// SPDX-License-Identifier: GPL-2.0-or-later
// Build a synthetic fixture with metal2vulkan's own test-container writer.
// This does not require Apple's SDK or a proprietary precompiled shader.
use metal2vulkan_devtools::metallib::{metallib, wrap, MtlbFunction};
use std::{env, fs, io};

fn main() -> io::Result<()> {
    let args: Vec<_> = env::args_os().collect();
    assert_eq!(args.len(), 5);
    let mut functions = Vec::new();
    for (i, name) in ["ryx_vertex", "ryx_fragment", "ryx_words"].into_iter().enumerate() {
        let module = fs::read(&args[i+1])?;
        functions.push(MtlbFunction {
            name,
            type_code: i as u8,
            bitcode: wrap(&module),
            constants: vec![],
            public: vec![],
            tags: vec![],
        });
    }
    fs::write(&args[4], metallib(&functions))
}
