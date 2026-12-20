use std::collections::HashMap;
use std::ffi::{CStr, CString};
use std::fs::File;
use std::io::Write;
use std::mem::{align_of, size_of};
use std::os::raw::c_char;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::ptr;
use std::str::FromStr;

use cranelift_codegen::ir::condcodes::{FloatCC, IntCC};
use cranelift_codegen::ir::{
    types, AbiParam, Block, InstBuilder, MemFlagsData, Signature, StackSlot, StackSlotData,
    StackSlotKind, TrapCode, Type, Value,
};
use cranelift_codegen::isa;
use cranelift_codegen::settings::{self, Configurable};
use cranelift_codegen::Context;
use cranelift_frontend::{FunctionBuilder, FunctionBuilderContext, Variable};
use cranelift_module::{DataDescription, DataId, FuncId, Linkage, Module};
use cranelift_object::{ObjectBuilder, ObjectModule};
use target_lexicon::Triple;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct VssClOperand {
    pub kind: u32,
    pub ty: u32,
    pub local: u32,
    pub bool_val: u8,
    pub int_val: i64,
    pub float_val: f64,
    pub data_sym: *const c_char,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct VssClRvalue {
    pub kind: u32,
    pub op: u32,
    pub target_ty: u32,
    pub addr_local: u32,
    pub aux_u64: u64,
    pub aux_u64_2: u64,
    pub lhs: VssClOperand,
    pub rhs: VssClOperand,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct VssClStmt {
    pub kind: u32,
    pub dest_local: u32,
    pub line: i32,
    pub col: i32,
    pub rvalue: VssClRvalue,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct VssClTerm {
    pub kind: u32,
    pub target_bb: u32,
    pub false_bb: u32,
    pub dest_local: u32,
    pub has_dest: u8,
    pub line: i32,
    pub col: i32,
    pub callee: *const c_char,
    pub args: *const VssClOperand,
    pub arg_count: usize,
    pub cond_or_ret: VssClOperand,
}

#[repr(C)]
pub struct VssClBlock {
    pub id: u32,
    pub stmts: *const VssClStmt,
    pub stmt_count: usize,
    pub term: VssClTerm,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct VssClLocal {
    pub id: u32,
    pub ty: u32,
    pub is_param: u8,
    pub needs_stack_slot: u8,
    pub size: u32,
    pub align: u32,
}

#[repr(C)]
pub struct VssClFunction {
    pub name: *const c_char,
    pub return_ty: u32,
    pub locals: *const VssClLocal,
    pub local_count: usize,
    pub blocks: *const VssClBlock,
    pub block_count: usize,
    pub entry_bb: u32,
}

#[repr(C)]
pub struct VssClFuncDecl {
    pub name: *const c_char,
    pub param_tys: *const u32,
    pub param_count: usize,
    pub return_ty: u32,
    pub is_external: u8,
}

#[repr(C)]
pub struct VssClGlobalDecl {
    pub name: *const c_char,
    pub size: usize,
    pub align: usize,
    pub is_mut: u8,
    pub init_data: *const u8,
    pub init_len: usize,
}

pub struct VssClContext {
    module: Option<ObjectModule>,
    codegen_ctx: Context,
    builder_ctx: FunctionBuilderContext,
    funcs: HashMap<String, (FuncId, Signature)>,
    globals: HashMap<String, DataId>,
    ptr_type: Type,
}

const VERSION_STR: &[u8] = b"cranelift-0.138.1\0";

fn set_err(out_err: *mut *mut c_char, msg: &str) {
    if out_err.is_null() {
        return;
    }
    let clean = msg.replace('\0', " ");
    if let Ok(cs) = CString::new(clean) {
        unsafe {
            *out_err = cs.into_raw();
        }
    }
}

unsafe fn slice_from_raw<'a, T>(
    ptr: *const T,
    count: usize,
    what: &str,
) -> Result<&'a [T], String> {
    if count == 0 {
        return Ok(&[]);
    }
    if ptr.is_null() {
        return Err(format!("null {what} pointer with non-zero count {count}"));
    }
    if (ptr as usize) % align_of::<T>() != 0 {
        return Err(format!("unaligned {what} pointer across C ABI"));
    }
    let max_elems = (isize::MAX as usize) / size_of::<T>().max(1);
    if count > max_elems {
        return Err(format!("{what} count {count} exceeds addressable limit"));
    }
    Ok(std::slice::from_raw_parts(ptr, count))
}

unsafe fn cstr_to_str<'a>(p: *const c_char) -> Result<&'a str, String> {
    if p.is_null() {
        return Err("null string pointer across C ABI".to_string());
    }
    CStr::from_ptr(p)
        .to_str()
        .map_err(|e| format!("invalid UTF-8 string: {e}"))
}

fn map_type(ty: u32, ptr_type: Type) -> Result<Option<Type>, String> {
    match ty {
        0 => Ok(None),            // UNIT
        1 => Ok(Some(types::I8)), // BOOL
        2 | 6 => Ok(Some(types::I8)),
        3 | 7 => Ok(Some(types::I16)),
        4 | 8 => Ok(Some(types::I32)),
        5 | 9 => Ok(Some(types::I64)),
        10 => Ok(Some(types::F32)),
        11 => Ok(Some(types::F64)),
        12 => Ok(Some(ptr_type)),
        _ => Err(format!("unsupported VssClType id {ty}")),
    }
}

fn is_unsigned(ty: u32) -> bool {
    matches!(ty, 6 | 7 | 8 | 9)
}

fn is_float(ty: u32) -> bool {
    matches!(ty, 10 | 11)
}

fn load_local(
    idx: usize,
    builder: &mut FunctionBuilder,
    vars: &[Option<Variable>],
    slots: &[Option<(StackSlot, Type)>],
    ptr_type: Type,
) -> Result<Value, String> {
    if let Some((slot, cl_ty)) = slots.get(idx).and_then(|s| *s) {
        return Ok(builder.ins().stack_load(ptr_type, cl_ty, slot, 0));
    }
    let var = vars
        .get(idx)
        .and_then(|v| *v)
        .ok_or_else(|| format!("operand references unmapped local _{idx}"))?;
    Ok(builder.use_var(var))
}

fn store_local(
    idx: usize,
    val: Value,
    builder: &mut FunctionBuilder,
    vars: &[Option<Variable>],
    slots: &[Option<(StackSlot, Type)>],
    expected_tys: &[Option<Type>],
    ptr_type: Type,
) -> Result<(), String> {
    if let Some(Some(exp_ty)) = expected_tys.get(idx) {
        let got_ty = builder.func.dfg.value_type(val);
        if got_ty != *exp_ty {
            return Err(format!(
                "type mismatch storing into local _{idx}: expected {exp_ty}, got {got_ty}"
            ));
        }
    }
    if let Some((slot, _)) = slots.get(idx).and_then(|s| *s) {
        builder.ins().stack_store(ptr_type, val, slot, 0);
    }
    if let Some(var) = vars.get(idx).and_then(|v| *v) {
        builder.def_var(var, val);
    }
    Ok(())
}

fn lower_operand(
    op: &VssClOperand,
    builder: &mut FunctionBuilder,
    vars: &[Option<Variable>],
    slots: &[Option<(StackSlot, Type)>],
    globals: &HashMap<String, DataId>,
    module: &mut ObjectModule,
    ptr_type: Type,
) -> Result<Option<Value>, String> {
    match op.kind {
        0 => Ok(None), // CONST_UNIT
        1 => Ok(Some(builder.ins().iconst(types::I8, if op.bool_val != 0 { 1 } else { 0 }))),
        2 => {
            let cl_ty = map_type(op.ty, ptr_type)?
                .ok_or_else(|| "integer constant cannot have Unit type".to_string())?;
            Ok(Some(builder.ins().iconst(cl_ty, op.int_val)))
        }
        3 => match op.ty {
            10 => Ok(Some(builder.ins().f32const(op.float_val as f32))),
            11 => Ok(Some(builder.ins().f64const(op.float_val))),
            _ => Err(format!("invalid float constant type {}", op.ty)),
        },
        4 | 5 => Ok(Some(load_local(op.local as usize, builder, vars, slots, ptr_type)?)),
        6 => {
            // LOCAL_ADDR
            let idx = op.local as usize;
            let (slot, _) = slots
                .get(idx)
                .and_then(|s| *s)
                .ok_or_else(|| format!("LOCAL_ADDR references local _{idx} without stack slot"))?;
            Ok(Some(builder.ins().stack_addr(ptr_type, slot, 0)))
        }
        7 => {
            // DATA_ADDR
            let sym = unsafe { cstr_to_str(op.data_sym) }?;
            let &data_id = globals
                .get(sym)
                .ok_or_else(|| format!("DATA_ADDR references undeclared global '{sym}'"))?;
            let gv = module.declare_data_in_func(data_id, builder.func);
            Ok(Some(builder.ins().symbol_value(ptr_type, gv)))
        }
        other => Err(format!("unsupported VssClOperandKind {other}")),
    }
}

fn lower_binary(
    bin_op: u32,
    lhs_ty: u32,
    lhs: Value,
    rhs: Value,
    builder: &mut FunctionBuilder,
) -> Result<Value, String> {
    if is_float(lhs_ty) {
        return match bin_op {
            0 => Ok(builder.ins().fadd(lhs, rhs)),
            1 => Ok(builder.ins().fsub(lhs, rhs)),
            2 => Ok(builder.ins().fmul(lhs, rhs)),
            3 => Ok(builder.ins().fdiv(lhs, rhs)),
            5 => Ok(builder.ins().fcmp(FloatCC::Equal, lhs, rhs)),
            6 => Ok(builder.ins().fcmp(FloatCC::NotEqual, lhs, rhs)),
            7 => Ok(builder.ins().fcmp(FloatCC::LessThan, lhs, rhs)),
            8 => Ok(builder.ins().fcmp(FloatCC::LessThanOrEqual, lhs, rhs)),
            9 => Ok(builder.ins().fcmp(FloatCC::GreaterThan, lhs, rhs)),
            10 => Ok(builder.ins().fcmp(FloatCC::GreaterThanOrEqual, lhs, rhs)),
            _ => Err(format!("unsupported float binary op {bin_op}")),
        };
    }

    let unsigned = is_unsigned(lhs_ty);
    match bin_op {
        0 => Ok(builder.ins().iadd(lhs, rhs)),
        1 => Ok(builder.ins().isub(lhs, rhs)),
        2 => Ok(builder.ins().imul(lhs, rhs)),
        3 => {
            builder.ins().trapz(rhs, TrapCode::INTEGER_DIVISION_BY_ZERO);
            if unsigned {
                Ok(builder.ins().udiv(lhs, rhs))
            } else {
                Ok(builder.ins().sdiv(lhs, rhs))
            }
        }
        4 => {
            builder.ins().trapz(rhs, TrapCode::INTEGER_DIVISION_BY_ZERO);
            if unsigned {
                Ok(builder.ins().urem(lhs, rhs))
            } else {
                Ok(builder.ins().srem(lhs, rhs))
            }
        }
        5 => Ok(builder.ins().icmp(IntCC::Equal, lhs, rhs)),
        6 => Ok(builder.ins().icmp(IntCC::NotEqual, lhs, rhs)),
        7 => Ok(builder.ins().icmp(
            if unsigned { IntCC::UnsignedLessThan } else { IntCC::SignedLessThan },
            lhs,
            rhs,
        )),
        8 => Ok(builder.ins().icmp(
            if unsigned { IntCC::UnsignedLessThanOrEqual } else { IntCC::SignedLessThanOrEqual },
            lhs,
            rhs,
        )),
        9 => Ok(builder.ins().icmp(
            if unsigned { IntCC::UnsignedGreaterThan } else { IntCC::SignedGreaterThan },
            lhs,
            rhs,
        )),
        10 => Ok(builder.ins().icmp(
            if unsigned { IntCC::UnsignedGreaterThanOrEqual } else { IntCC::SignedGreaterThanOrEqual },
            lhs,
            rhs,
        )),
        11 => Ok(builder.ins().band(lhs, rhs)),
        12 => Ok(builder.ins().bor(lhs, rhs)),
        other => Err(format!("unsupported integer/bool binary op {other}")),
    }
}

fn lower_cast(
    src_ty: u32,
    dst_ty: u32,
    val: Value,
    builder: &mut FunctionBuilder,
    ptr_type: Type,
) -> Result<Value, String> {
    if src_ty == dst_ty {
        return Ok(val);
    }
    let dst_cl = map_type(dst_ty, ptr_type)?
        .ok_or_else(|| "cannot cast to Unit type".to_string())?;
    let src_cl = map_type(src_ty, ptr_type)?
        .ok_or_else(|| "cannot cast from Unit type".to_string())?;

    if !is_float(src_ty) && !is_float(dst_ty) {
        let src_bits = src_cl.bits();
        let dst_bits = dst_cl.bits();
        if src_bits == dst_bits {
            return Ok(val);
        } else if dst_bits > src_bits {
            if is_unsigned(src_ty) || src_ty == 1 {
                return Ok(builder.ins().uextend(dst_cl, val));
            } else {
                return Ok(builder.ins().sextend(dst_cl, val));
            }
        } else {
            return Ok(builder.ins().ireduce(dst_cl, val));
        }
    }

    if !is_float(src_ty) && is_float(dst_ty) {
        if is_unsigned(src_ty) {
            return Ok(builder.ins().fcvt_from_uint(dst_cl, val));
        } else {
            return Ok(builder.ins().fcvt_from_sint(dst_cl, val));
        }
    }

    if is_float(src_ty) && !is_float(dst_ty) {
        if is_unsigned(dst_ty) {
            return Ok(builder.ins().fcvt_to_uint_sat(dst_cl, val));
        } else {
            return Ok(builder.ins().fcvt_to_sint_sat(dst_cl, val));
        }
    }

    // Float to float
    if src_cl.bits() < dst_cl.bits() {
        Ok(builder.ins().fpromote(dst_cl, val))
    } else {
        Ok(builder.ins().fdemote(dst_cl, val))
    }
}

#[no_mangle]
pub extern "C" fn vss_cl_version() -> *const c_char {
    VERSION_STR.as_ptr() as *const c_char
}

#[no_mangle]
pub extern "C" fn vss_cl_is_target_supported(target_triple: *const c_char) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        let Ok(tstr) = (unsafe { cstr_to_str(target_triple) }) else {
            return 0;
        };
        let Ok(triple) = Triple::from_str(tstr) else {
            return 0;
        };
        if isa::lookup(triple).is_ok() { 1 } else { 0 }
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub extern "C" fn vss_cl_context_create(
    target_triple: *const c_char,
    module_name: *const c_char,
    is_pic: u8,
    out_err: *mut *mut c_char,
) -> *mut VssClContext {
    match catch_unwind(AssertUnwindSafe(|| {
        let tstr = unsafe { cstr_to_str(target_triple) }?;
        let mname = unsafe { cstr_to_str(module_name) }?;
        if mname.is_empty() {
            return Err("module_name cannot be empty".to_string());
        }
        let triple = Triple::from_str(tstr)
            .map_err(|e| format!("invalid target triple '{tstr}': {e}"))?;

        let mut flag_builder = settings::builder();
        if is_pic != 0 {
            let _ = flag_builder.set("is_pic", "true");
        }
        let _ = flag_builder.set("opt_level", "none");

        let isa_builder = isa::lookup(triple)
            .map_err(|e| format!("unsupported target '{tstr}': {e}"))?;
        let isa = isa_builder
            .finish(settings::Flags::new(flag_builder))
            .map_err(|e| format!("ISA initialization failed: {e}"))?;

        let ptr_type = isa.pointer_type();
        let obj_builder = ObjectBuilder::new(isa, mname, cranelift_module::default_libcall_names())
            .map_err(|e| format!("ObjectBuilder failed: {e}"))?;

        let module = ObjectModule::new(obj_builder);
        let codegen_ctx = module.make_context();

        Ok(Box::into_raw(Box::new(VssClContext {
            module: Some(module),
            codegen_ctx,
            builder_ctx: FunctionBuilderContext::new(),
            funcs: HashMap::new(),
            globals: HashMap::new(),
            ptr_type,
        })))
    })) {
        Ok(Ok(p)) => p,
        Ok(Err(e)) => {
            set_err(out_err, &e);
            ptr::null_mut()
        }
        Err(_) => {
            set_err(out_err, "internal Rust panic in vss_cl_context_create");
            ptr::null_mut()
        }
    }
}

#[no_mangle]
pub extern "C" fn vss_cl_context_destroy(ctx: *mut VssClContext) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if !ctx.is_null() {
            unsafe {
                drop(Box::from_raw(ctx));
            }
        }
    }));
}

#[no_mangle]
pub extern "C" fn vss_cl_declare_global(
    ctx: *mut VssClContext,
    decl: *const VssClGlobalDecl,
    out_err: *mut *mut c_char,
) -> u8 {
    match catch_unwind(AssertUnwindSafe(|| -> Result<(), String> {
        if ctx.is_null() || decl.is_null() {
            return Err("null pointer passed to vss_cl_declare_global".to_string());
        }
        let ctx = unsafe { &mut *ctx };
        let decl = unsafe { &*decl };
        let module = ctx
            .module
            .as_mut()
            .ok_or_else(|| "module already finalized".to_string())?;
        let name = unsafe { cstr_to_str(decl.name) }?;
        if name.is_empty() {
            return Err("global name cannot be empty".to_string());
        }
        if decl.align != 0 && !decl.align.is_power_of_two() {
            return Err(format!("global '{name}' alignment {} must be a power of two", decl.align));
        }
        let linkage = if decl.is_mut != 0 || decl.init_data.is_null() {
            Linkage::Export
        } else {
            Linkage::Local
        };
        let data_id = module
            .declare_data(name, linkage, decl.is_mut != 0, false)
            .map_err(|e| format!("declare_data '{name}' failed: {e}"))?;
        let mut desc = DataDescription::new();
        if !decl.init_data.is_null() && decl.init_len > 0 {
            let bytes = unsafe { slice_from_raw(decl.init_data, decl.init_len, "init_data") }?;
            desc.define(bytes.to_vec().into_boxed_slice());
        } else {
            desc.define_zeroinit(decl.size.max(1));
        }
        if decl.align > 0 {
            desc.set_align(decl.align as u64);
        }
        module
            .define_data(data_id, &desc)
            .map_err(|e| format!("define_data '{name}' failed: {e}"))?;
        ctx.globals.insert(name.to_string(), data_id);
        Ok(())
    })) {
        Ok(Ok(())) => 1,
        Ok(Err(e)) => {
            set_err(out_err, &e);
            0
        }
        Err(_) => {
            set_err(out_err, "internal Rust panic in vss_cl_declare_global");
            0
        }
    }
}

#[no_mangle]
pub extern "C" fn vss_cl_declare_function(
    ctx: *mut VssClContext,
    decl: *const VssClFuncDecl,
    out_err: *mut *mut c_char,
) -> u8 {
    match catch_unwind(AssertUnwindSafe(|| -> Result<(), String> {
        if ctx.is_null() || decl.is_null() {
            return Err("null pointer passed to vss_cl_declare_function".to_string());
        }
        let ctx = unsafe { &mut *ctx };
        let decl = unsafe { &*decl };
        let module = ctx
            .module
            .as_mut()
            .ok_or_else(|| "module already finalized".to_string())?;
        let name = unsafe { cstr_to_str(decl.name) }?;
        if name.is_empty() {
            return Err("function name cannot be empty".to_string());
        }

        let mut sig = module.make_signature();
        let param_tys = unsafe { slice_from_raw(decl.param_tys, decl.param_count, "param_tys") }?;
        for &pt in param_tys {
            match map_type(pt, ctx.ptr_type) {
                Ok(Some(cl_t)) => sig.params.push(AbiParam::new(cl_t)),
                Ok(None) => {} // Unit param omitted
                Err(e) => return Err(format!("function '{name}' param: {e}")),
            }
        }
        match map_type(decl.return_ty, ctx.ptr_type) {
            Ok(Some(cl_r)) => sig.returns.push(AbiParam::new(cl_r)),
            Ok(None) => {}
            Err(e) => return Err(format!("function '{name}' return: {e}")),
        }

        if let Some((_, existing_sig)) = ctx.funcs.get(name) {
            if existing_sig != &sig {
                return Err(format!("function '{name}' redeclared with mismatched signature"));
            }
            return Ok(());
        }

        let linkage = if decl.is_external != 0 {
            Linkage::Import
        } else {
            Linkage::Export
        };
        let func_id = module
            .declare_function(name, linkage, &sig)
            .map_err(|e| format!("declare_function '{name}' failed: {e}"))?;
        ctx.funcs.insert(name.to_string(), (func_id, sig));
        Ok(())
    })) {
        Ok(Ok(())) => 1,
        Ok(Err(e)) => {
            set_err(out_err, &e);
            0
        }
        Err(_) => {
            set_err(out_err, "internal Rust panic in vss_cl_declare_function");
            0
        }
    }
}

#[no_mangle]
pub extern "C" fn vss_cl_compile_function(
    ctx: *mut VssClContext,
    fn_desc: *const VssClFunction,
    out_err: *mut *mut c_char,
) -> u8 {
    match catch_unwind(AssertUnwindSafe(|| -> Result<(), String> {
        if ctx.is_null() || fn_desc.is_null() {
            return Err("null pointer passed to vss_cl_compile_function".to_string());
        }
        let ctx = unsafe { &mut *ctx };
        let fn_desc = unsafe { &*fn_desc };

        let name = unsafe { cstr_to_str(fn_desc.name) }?.to_string();
        if name.is_empty() {
            return Err("function name cannot be empty".to_string());
        }

        let (func_id, sig) = ctx
            .funcs
            .get(&name)
            .cloned()
            .ok_or_else(|| format!("function '{name}' not declared before compilation"))?;
        let module = ctx
            .module
            .as_mut()
            .ok_or_else(|| "module already finalized".to_string())?;

        let locals = unsafe { slice_from_raw(fn_desc.locals, fn_desc.local_count, "locals") }?;
        let blocks = unsafe { slice_from_raw(fn_desc.blocks, fn_desc.block_count, "blocks") }?;
        if blocks.is_empty() {
            return Err(format!("function '{name}' has 0 basic blocks"));
        }

        ctx.codegen_ctx.func.signature = sig.clone();
        let ptr_type = ctx.ptr_type;
        let frontend_config = module.isa().frontend_config();
        let res: Result<(), String> = (|| {
            let entry_idx = fn_desc.entry_bb as usize;
            if entry_idx >= blocks.len() {
                return Err(format!("invalid entry_bb {} in '{name}'", fn_desc.entry_bb));
            }

            // Validate expected return type matches declared signature.
            let expected_ret = map_type(fn_desc.return_ty, ptr_type)?;
            let sig_ret = sig.returns.first().map(|r| r.value_type);
            if expected_ret != sig_ret {
                return Err(format!(
                    "function '{name}' return_ty mismatch against declared signature"
                ));
            }

            // Compute reachable blocks from entry_idx so dead join blocks with empty returns
            // do not trigger Cranelift IR verifier errors.
            let mut reachable = vec![false; blocks.len()];
            let mut stack = vec![entry_idx];
            while let Some(bi) = stack.pop() {
                if bi >= blocks.len() || reachable[bi] {
                    continue;
                }
                reachable[bi] = true;
                let t = &blocks[bi].term;
                match t.kind {
                    0 | 2 => stack.push(t.target_bb as usize), // GOTO / CALL
                    1 => {
                    stack.push(t.target_bb as usize);
                    stack.push(t.false_bb as usize);
                }
                _ => {}
            }
        }

        let mut builder = FunctionBuilder::new(&mut ctx.codegen_ctx.func, &mut ctx.builder_ctx);

        let mut cl_blocks: Vec<Option<Block>> = vec![None; blocks.len()];
        for (i, &is_reach) in reachable.iter().enumerate() {
            if is_reach {
                cl_blocks[i] = Some(builder.create_block());
            }
        }
        let entry_cl_bb = cl_blocks[entry_idx].unwrap();
        builder.append_block_params_for_function_params(entry_cl_bb);

        let mut vars: Vec<Option<Variable>> = vec![None; locals.len()];
        let mut slots: Vec<Option<(StackSlot, Type)>> = vec![None; locals.len()];
        let mut expected_tys: Vec<Option<Type>> = vec![None; locals.len()];
        let mut param_slot_idx = 0usize;

        for (i, loc) in locals.iter().enumerate() {
            if let Some(cl_ty) = map_type(loc.ty, ptr_type)? {
                let var = builder.declare_var(cl_ty);
                vars[i] = Some(var);
                expected_tys[i] = Some(cl_ty);
                if loc.needs_stack_slot != 0 {
                    let sz = if loc.size > 0 { loc.size } else { cl_ty.bytes() };
                    let align_shift = if loc.align > 1 && loc.align.is_power_of_two() {
                        loc.align.trailing_zeros() as u8
                    } else {
                        0
                    };
                    let slot = builder.create_sized_stack_slot(StackSlotData::new(
                        StackSlotKind::ExplicitSlot,
                        sz,
                        align_shift,
                    ));
                    slots[i] = Some((slot, cl_ty));
                }
            }
        }

        // Bind entry block parameters to parameter locals.
        builder.switch_to_block(entry_cl_bb);
        for (i, loc) in locals.iter().enumerate() {
            if loc.is_param != 0 {
                if vars[i].is_some() {
                    let pval = builder.block_params(entry_cl_bb)[param_slot_idx];
                    param_slot_idx += 1;
                    store_local(i, pval, &mut builder, &vars, &slots, &expected_tys, ptr_type)?;
                }
            }
        }

        for (bidx, bb) in blocks.iter().enumerate() {
            let Some(cur_cl_bb) = cl_blocks[bidx] else {
                continue;
            };
            if bidx != entry_idx {
                builder.switch_to_block(cur_cl_bb);
            }
            let stmts = unsafe { slice_from_raw(bb.stmts, bb.stmt_count, "stmts") }?;

            for st in stmts {
                match st.kind {
                    1 => {} // NOP
                    0 => {
                        // ASSIGN
                        let val_opt: Option<Value> = match st.rvalue.kind {
                            0 => lower_operand(&st.rvalue.lhs, &mut builder, &vars, &slots, &ctx.globals, module, ptr_type)?,
                            1 => {
                                let l = lower_operand(&st.rvalue.lhs, &mut builder, &vars, &slots, &ctx.globals, module, ptr_type)?
                                    .ok_or_else(|| "binary lhs cannot be Unit".to_string())?;
                                let r = lower_operand(&st.rvalue.rhs, &mut builder, &vars, &slots, &ctx.globals, module, ptr_type)?
                                    .ok_or_else(|| "binary rhs cannot be Unit".to_string())?;
                                Some(lower_binary(st.rvalue.op, st.rvalue.lhs.ty, l, r, &mut builder)?)
                            }
                            2 => {
                                let v = lower_operand(&st.rvalue.lhs, &mut builder, &vars, &slots, &ctx.globals, module, ptr_type)?
                                    .ok_or_else(|| "unary operand cannot be Unit".to_string())?;
                                match st.rvalue.op {
                                    0 => {
                                        if is_float(st.rvalue.lhs.ty) {
                                            Some(builder.ins().fneg(v))
                                        } else {
                                            Some(builder.ins().ineg(v))
                                        }
                                    }
                                    1 => {
                                        let one = builder.ins().iconst(types::I8, 1);
                                        Some(builder.ins().bxor(v, one))
                                    }
                                    other => return Err(format!("unsupported unary op {other}")),
                                }
                            }
                            3 => {
                                let v = lower_operand(&st.rvalue.lhs, &mut builder, &vars, &slots, &ctx.globals, module, ptr_type)?
                                    .ok_or_else(|| "cast operand cannot be Unit".to_string())?;
                                Some(lower_cast(
                                    st.rvalue.lhs.ty,
                                    st.rvalue.target_ty,
                                    v,
                                    &mut builder,
                                    ptr_type,
                                )?)
                            }
                            4 => {
                                // STACK_ADDR
                                let target_loc = st.rvalue.addr_local as usize;
                                let (slot, _) = slots
                                    .get(target_loc)
                                    .and_then(|s| *s)
                                    .ok_or_else(|| format!("missing stack slot for local _{target_loc}"))?;
                                Some(builder.ins().stack_addr(ptr_type, slot, 0))
                            }
                            5 => {
                                // MEM_LOAD: load target_ty from *(lhs + aux_u64)
                                let base_ptr = lower_operand(&st.rvalue.lhs, &mut builder, &vars, &slots, &ctx.globals, module, ptr_type)?
                                    .ok_or_else(|| "MEM_LOAD base address cannot be Unit".to_string())?;
                                let load_ty = map_type(st.rvalue.target_ty, ptr_type)?
                                    .ok_or_else(|| "MEM_LOAD target_ty cannot be Unit".to_string())?;
                                let off = i32::try_from(st.rvalue.aux_u64)
                                    .map_err(|_| "MEM_LOAD offset overflow".to_string())?;
                                Some(builder.ins().load(load_ty, MemFlagsData::trusted(), base_ptr, off))
                            }
                            6 => {
                                // INDEX_ADDR: bounds-checked base + idx * aux_u64 (stride), len = aux_u64_2
                                let base_ptr = lower_operand(&st.rvalue.lhs, &mut builder, &vars, &slots, &ctx.globals, module, ptr_type)?
                                    .ok_or_else(|| "INDEX_ADDR base address cannot be Unit".to_string())?;
                                let mut idx_val = lower_operand(&st.rvalue.rhs, &mut builder, &vars, &slots, &ctx.globals, module, ptr_type)?
                                    .ok_or_else(|| "INDEX_ADDR index cannot be Unit".to_string())?;
                                let idx_ty = builder.func.dfg.value_type(idx_val);
                                if idx_ty != ptr_type {
                                    if idx_ty.bits() < ptr_type.bits() {
                                        idx_val = if is_unsigned(st.rvalue.rhs.ty) {
                                            builder.ins().uextend(ptr_type, idx_val)
                                        } else {
                                            builder.ins().sextend(ptr_type, idx_val)
                                        };
                                    } else {
                                        idx_val = builder.ins().ireduce(ptr_type, idx_val);
                                    }
                                }
                                let arr_len = i64::try_from(st.rvalue.aux_u64_2)
                                    .map_err(|_| "INDEX_ADDR array length exceeds i64::MAX".to_string())?;
                                let stride_i64 = i64::try_from(st.rvalue.aux_u64)
                                    .map_err(|_| "INDEX_ADDR stride exceeds i64::MAX".to_string())?;
                                if st.rvalue.aux_u64.checked_mul(st.rvalue.aux_u64_2).is_none() {
                                    return Err("INDEX_ADDR total array size overflow".to_string());
                                }
                                let oob = builder.ins().icmp_imm(IntCC::UnsignedGreaterThanOrEqual, idx_val, arr_len);
                                builder.ins().trapnz(oob, TrapCode::HEAP_OUT_OF_BOUNDS);
                                let stride_val = builder.ins().iconst(ptr_type, stride_i64);
                                let byte_off = builder.ins().imul(idx_val, stride_val);
                                Some(builder.ins().iadd(base_ptr, byte_off))
                            }
                            7 => {
                                // ADDR_OFFSET: lhs + aux_u64
                                let base_ptr = lower_operand(&st.rvalue.lhs, &mut builder, &vars, &slots, &ctx.globals, module, ptr_type)?
                                    .ok_or_else(|| "ADDR_OFFSET base address cannot be Unit".to_string())?;
                                if st.rvalue.aux_u64 == 0 {
                                    Some(base_ptr)
                                } else {
                                    let off_i64 = i64::try_from(st.rvalue.aux_u64)
                                        .map_err(|_| "ADDR_OFFSET offset exceeds i64::MAX".to_string())?;
                                    Some(builder.ins().iadd_imm(base_ptr, off_i64))
                                }
                            }
                            other => return Err(format!("unsupported rvalue kind {other}")),
                        };

                        let dst = st.dest_local as usize;
                        if dst >= locals.len() {
                            return Err(format!("ASSIGN out-of-bounds dest_local _{dst}"));
                        }
                        if let Some(val) = val_opt {
                            store_local(dst, val, &mut builder, &vars, &slots, &expected_tys, ptr_type)?;
                        }
                    }
                    2 => {
                        // DEREF_STORE: *ptr_local = rvalue.lhs
                        let ptr_idx = st.dest_local as usize;
                        let ptr_loc = locals
                            .get(ptr_idx)
                            .ok_or_else(|| format!("DEREF_STORE out-of-bounds local _{ptr_idx}"))?;
                        if ptr_loc.ty != 12 {
                            return Err(format!("DEREF_STORE local _{ptr_idx} is not a pointer type"));
                        }
                        let addr = load_local(ptr_idx, &mut builder, &vars, &slots, ptr_type)?;
                        if let Some(val) = lower_operand(&st.rvalue.lhs, &mut builder, &vars, &slots, &ctx.globals, module, ptr_type)? {
                            builder.ins().store(MemFlagsData::trusted(), val, addr, 0);
                        }
                    }
                    3 => {
                        // DEREF_LOAD: dst = *ptr_local (rvalue.lhs is ptr operand)
                        if st.rvalue.lhs.ty != 12 {
                            return Err("DEREF_LOAD operand is not a pointer type".to_string());
                        }
                        let ptr_val = lower_operand(&st.rvalue.lhs, &mut builder, &vars, &slots, &ctx.globals, module, ptr_type)?
                            .ok_or_else(|| "deref load address cannot be Unit".to_string())?;
                        let dst = st.dest_local as usize;
                        if dst >= locals.len() {
                            return Err(format!("DEREF_LOAD out-of-bounds dest_local _{dst}"));
                        }
                        if vars[dst].is_some() {
                            let load_ty = map_type(locals[dst].ty, ptr_type)?
                                .ok_or_else(|| "deref load dest cannot be Unit".to_string())?;
                            let loaded = builder.ins().load(load_ty, MemFlagsData::trusted(), ptr_val, 0);
                            store_local(dst, loaded, &mut builder, &vars, &slots, &expected_tys, ptr_type)?;
                        }
                    }
                    4 => {
                        // MEM_STORE: *(addr_in_dest_or_slot + aux_u64) = rvalue.lhs
                        let dst = st.dest_local as usize;
                        if dst >= locals.len() {
                            return Err(format!("MEM_STORE out-of-bounds dest_local _{dst}"));
                        }
                        let dst_addr = if st.rvalue.target_ty != 0 {
                            let (slot, _) = slots
                                .get(dst)
                                .and_then(|s| *s)
                                .ok_or_else(|| format!("MEM_STORE missing stack slot for _{dst}"))?;
                            builder.ins().stack_addr(ptr_type, slot, 0)
                        } else {
                            load_local(dst, &mut builder, &vars, &slots, ptr_type)?
                        };
                        if let Some(val) = lower_operand(&st.rvalue.lhs, &mut builder, &vars, &slots, &ctx.globals, module, ptr_type)? {
                            let off = i32::try_from(st.rvalue.aux_u64)
                                .map_err(|_| "MEM_STORE offset overflow".to_string())?;
                            builder.ins().store(MemFlagsData::trusted(), val, dst_addr, off);
                        }
                    }
                    5 => {
                        // MEM_COPY: copy aux_u64 bytes from rvalue.lhs (ptr) to dst (stack slot if target_ty!=0 else ptr local) + aux_u64_2
                        let dst = st.dest_local as usize;
                        if dst >= locals.len() {
                            return Err(format!("MEM_COPY out-of-bounds dest_local _{dst}"));
                        }
                        let src_ptr = lower_operand(&st.rvalue.lhs, &mut builder, &vars, &slots, &ctx.globals, module, ptr_type)?
                            .ok_or_else(|| "MEM_COPY src cannot be Unit".to_string())?;
                        let dst_ptr = if st.rvalue.target_ty != 0 {
                            let (slot, _) = slots
                                .get(dst)
                                .and_then(|s| *s)
                                .ok_or_else(|| format!("MEM_COPY missing stack slot for _{dst}"))?;
                            builder.ins().stack_addr(ptr_type, slot, 0)
                        } else {
                            load_local(dst, &mut builder, &vars, &slots, ptr_type)?
                        };
                        let dst_off = st.rvalue.aux_u64_2 as i32;
                        let total = st.rvalue.aux_u64 as usize;
                        let mut off = 0usize;
                        while off + 8 <= total {
                            let w = builder.ins().load(types::I64, MemFlagsData::trusted(), src_ptr, off as i32);
                            builder.ins().store(MemFlagsData::trusted(), w, dst_ptr, dst_off + (off as i32));
                            off += 8;
                        }
                        while off < total {
                            let b = builder.ins().load(types::I8, MemFlagsData::trusted(), src_ptr, off as i32);
                            builder.ins().store(MemFlagsData::trusted(), b, dst_ptr, dst_off + (off as i32));
                            off += 1;
                        }
                    }
                    6 => {
                        // MEM_ZERO: zero aux_u64 bytes at dst (stack slot if target_ty!=0 else ptr local) + aux_u64_2
                        let dst = st.dest_local as usize;
                        if dst >= locals.len() {
                            return Err(format!("MEM_ZERO out-of-bounds dest_local _{dst}"));
                        }
                        let dst_ptr = if st.rvalue.target_ty != 0 {
                            let (slot, _) = slots
                                .get(dst)
                                .and_then(|s| *s)
                                .ok_or_else(|| format!("MEM_ZERO missing stack slot for _{dst}"))?;
                            builder.ins().stack_addr(ptr_type, slot, 0)
                        } else {
                            load_local(dst, &mut builder, &vars, &slots, ptr_type)?
                        };
                        let dst_off = st.rvalue.aux_u64_2 as i32;
                        let total = st.rvalue.aux_u64 as usize;
                        let z64 = builder.ins().iconst(types::I64, 0);
                        let z8 = builder.ins().iconst(types::I8, 0);
                        let mut off = 0usize;
                        while off + 8 <= total {
                            builder.ins().store(MemFlagsData::trusted(), z64, dst_ptr, dst_off + (off as i32));
                            off += 8;
                        }
                        while off < total {
                            builder.ins().store(MemFlagsData::trusted(), z8, dst_ptr, dst_off + (off as i32));
                            off += 1;
                        }
                    }
                    other => return Err(format!("unsupported statement kind {other}")),
                }
            }

            let term = &bb.term;
            match term.kind {
                0 => {
                    // GOTO
                    let tgt = cl_blocks
                        .get(term.target_bb as usize)
                        .and_then(|b| *b)
                        .ok_or_else(|| format!("invalid goto target bb{}", term.target_bb))?;
                    builder.ins().jump(tgt, &[]);
                }
                1 => {
                    // SWITCH_BOOL
                    let cond = lower_operand(&term.cond_or_ret, &mut builder, &vars, &slots, &ctx.globals, module, ptr_type)?
                        .ok_or_else(|| "switch_bool condition cannot be Unit".to_string())?;
                    let tbb = cl_blocks
                        .get(term.target_bb as usize)
                        .and_then(|b| *b)
                        .ok_or_else(|| format!("invalid true_bb bb{}", term.target_bb))?;
                    let fbb = cl_blocks
                        .get(term.false_bb as usize)
                        .and_then(|b| *b)
                        .ok_or_else(|| format!("invalid false_bb bb{}", term.false_bb))?;
                    builder.ins().brif(cond, tbb, &[], fbb, &[]);
                }
                2 => {
                    // CALL
                    let callee_name = unsafe { cstr_to_str(term.callee) }?;
                    let (callee_id, callee_sig) = ctx
                        .funcs
                        .get(callee_name)
                        .cloned()
                        .ok_or_else(|| format!("undeclared callee '{callee_name}'"))?;
                    let args_slice = unsafe { slice_from_raw(term.args, term.arg_count, "call args") }?;
                    let mut arg_vals = Vec::with_capacity(args_slice.len());
                    for a in args_slice {
                        if a.kind == 8 {
                            let fname = unsafe { cstr_to_str(a.data_sym) }?;
                            let (fid, _) = ctx
                                .funcs
                                .get(fname)
                                .ok_or_else(|| format!("FUNC_ADDR references undeclared function '{fname}'"))?;
                            let fref = module.declare_func_in_func(*fid, builder.func);
                            arg_vals.push(builder.ins().func_addr(ptr_type, fref));
                        } else if let Some(av) = lower_operand(a, &mut builder, &vars, &slots, &ctx.globals, module, ptr_type)? {
                            arg_vals.push(av);
                        }
                    }
                    if arg_vals.len() != callee_sig.params.len() {
                        return Err(format!(
                            "call to '{callee_name}' argument count mismatch: expected {}, got {}",
                            callee_sig.params.len(),
                            arg_vals.len()
                        ));
                    }
                    for (ai, (&av, &param)) in arg_vals.iter().zip(callee_sig.params.iter()).enumerate() {
                        let got_ty = builder.func.dfg.value_type(av);
                        if got_ty != param.value_type {
                            return Err(format!(
                                "call to '{callee_name}' arg {ai} type mismatch: expected {}, got {got_ty}",
                                param.value_type
                            ));
                        }
                    }
                    let callee_ref = module.declare_func_in_func(callee_id, builder.func);
                    let call_inst = builder.ins().call(callee_ref, &arg_vals);
                    if term.has_dest != 0 {
                        let dst = term.dest_local as usize;
                        if dst >= locals.len() {
                            return Err(format!("CALL out-of-bounds dest_local _{dst}"));
                        }
                        let results = builder.inst_results(call_inst);
                        if let Some(&r0) = results.first() {
                            store_local(dst, r0, &mut builder, &vars, &slots, &expected_tys, ptr_type)?;
                        }
                    }
                    let next_bb = cl_blocks
                        .get(term.target_bb as usize)
                        .and_then(|b| *b)
                        .ok_or_else(|| format!("invalid call next_bb bb{}", term.target_bb))?;
                    builder.ins().jump(next_bb, &[]);
                }
                3 => {
                    // RETURN
                    if term.has_dest != 0 {
                        if let Some(rv) = lower_operand(&term.cond_or_ret, &mut builder, &vars, &slots, &ctx.globals, module, ptr_type)? {
                            let got_ty = builder.func.dfg.value_type(rv);
                            let Some(exp_ty) = expected_ret else {
                                return Err(format!("Unit function '{name}' cannot return a value"));
                            };
                            if got_ty != exp_ty {
                                return Err(format!(
                                    "function '{name}' return type mismatch: expected {exp_ty}, got {got_ty}"
                                ));
                            }
                            builder.ins().return_(&[rv]);
                        } else if expected_ret.is_some() {
                            return Err(format!("non-Unit function '{name}' returned Unit"));
                        } else {
                            builder.ins().return_(&[]);
                        }
                    } else if fn_desc.return_ty != 0 {
                        if vars.first().and_then(|v| *v).is_some() {
                            let rv = load_local(0, &mut builder, &vars, &slots, ptr_type)?;
                            builder.ins().return_(&[rv]);
                        } else {
                            return Err(format!("missing return value in '{name}'"));
                        }
                    } else {
                        builder.ins().return_(&[]);
                    }
                }
                4 => {
                    // UNREACHABLE
                    builder.ins().trap(TrapCode::user(1).unwrap());
                }
                other => return Err(format!("unsupported terminator kind {other}")),
            }
        }

        builder.seal_all_blocks();
        builder.finalize(frontend_config);
        Ok(())
    })();

        if let Err(e) = res {
            ctx.codegen_ctx.clear();
            ctx.builder_ctx = FunctionBuilderContext::new();
            return Err(e);
        }

        if let Err(e) = module.define_function(func_id, &mut ctx.codegen_ctx) {
            ctx.codegen_ctx.clear();
            ctx.builder_ctx = FunctionBuilderContext::new();
            return Err(format!("define_function '{name}' failed: {e:?}"));
        }
        ctx.codegen_ctx.clear();
        Ok(())
    })) {
        Ok(Ok(())) => 1,
        Ok(Err(e)) => {
            set_err(out_err, &e);
            0
        }
        Err(_) => {
            set_err(out_err, "internal Rust panic in vss_cl_compile_function");
            0
        }
    }
}

#[no_mangle]
pub extern "C" fn vss_cl_emit_object(
    ctx: *mut VssClContext,
    output_path: *const c_char,
    out_err: *mut *mut c_char,
) -> u8 {
    match catch_unwind(AssertUnwindSafe(|| -> Result<(), String> {
        if ctx.is_null() {
            return Err("null context passed to vss_cl_emit_object".to_string());
        }
        let ctx = unsafe { &mut *ctx };
        let path = unsafe { cstr_to_str(output_path) }?;
        if path.is_empty() {
            return Err("output_path cannot be empty".to_string());
        }
        let module = ctx
            .module
            .take()
            .ok_or_else(|| "object already emitted for this context".to_string())?;
        let product = module.finish();
        let bytes = product
            .emit()
            .map_err(|e| format!("object emit failed: {e}"))?;
        File::create(path)
            .and_then(|mut f| f.write_all(&bytes))
            .map_err(|e| format!("failed to write object file '{path}': {e}"))?;
        Ok(())
    })) {
        Ok(Ok(())) => 1,
        Ok(Err(e)) => {
            set_err(out_err, &e);
            0
        }
        Err(_) => {
            set_err(out_err, "internal Rust panic in vss_cl_emit_object");
            0
        }
    }
}

#[no_mangle]
pub extern "C" fn vss_cl_free_string(s: *mut c_char) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if !s.is_null() {
            unsafe {
                drop(CString::from_raw(s));
            }
        }
    }));
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::CString;

    #[test]
    fn ffi_rejects_null_and_malformed_inputs_without_panicking() {
        let mut err: *mut c_char = ptr::null_mut();
        assert!(vss_cl_context_create(ptr::null(), ptr::null(), 0, &mut err).is_null());
        assert!(!err.is_null());
        vss_cl_free_string(err);
        err = ptr::null_mut();

        let triple = CString::new("x86_64-pc-windows-msvc").unwrap();
        let mname = CString::new("unit_test").unwrap();
        let ctx = vss_cl_context_create(triple.as_ptr(), mname.as_ptr(), 0, &mut err);
        assert!(!ctx.is_null());
        assert!(err.is_null());

        // Non-power-of-two alignment rejected cleanly
        let gname = CString::new("bad_global").unwrap();
        let gdecl = VssClGlobalDecl {
            name: gname.as_ptr(),
            size: 8,
            align: 3,
            is_mut: 0,
            init_data: ptr::null(),
            init_len: 0,
        };
        assert_eq!(vss_cl_declare_global(ctx, &gdecl, &mut err), 0);
        assert!(!err.is_null());
        vss_cl_free_string(err);
        err = ptr::null_mut();

        // Null param_tys with non-zero param_count rejected cleanly
        let fname = CString::new("f").unwrap();
        let fdecl_bad = VssClFuncDecl {
            name: fname.as_ptr(),
            param_tys: ptr::null(),
            param_count: 2,
            return_ty: 5,
            is_external: 0,
        };
        assert_eq!(vss_cl_declare_function(ctx, &fdecl_bad, &mut err), 0);
        assert!(!err.is_null());
        vss_cl_free_string(err);
        err = ptr::null_mut();

        // Valid declare + mismatched redeclare rejected cleanly
        let fdecl_ok = VssClFuncDecl {
            name: fname.as_ptr(),
            param_tys: ptr::null(),
            param_count: 0,
            return_ty: 5,
            is_external: 0,
        };
        assert_eq!(vss_cl_declare_function(ctx, &fdecl_ok, &mut err), 1);
        let fdecl_mismatch = VssClFuncDecl {
            name: fname.as_ptr(),
            param_tys: ptr::null(),
            param_count: 0,
            return_ty: 11,
            is_external: 0,
        };
        assert_eq!(vss_cl_declare_function(ctx, &fdecl_mismatch, &mut err), 0);
        assert!(!err.is_null());
        vss_cl_free_string(err);

        vss_cl_context_destroy(ctx);
    }
}
