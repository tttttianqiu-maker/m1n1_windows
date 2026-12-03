// SPDX-License-Identifier: MIT
use core::ffi::*;
use core::mem::size_of;

use crate::c_size_t;

#[derive(Debug)]
pub enum AdtError {
    NotFound = -1,
    BadOffset = -4,
    BadPath = -5,
    BadNCells = -14,
    BadValue = -15,
    BadLength = -20,
}

const ADT_ALIGN: usize = 4;
const ADT_MAX_DEPTH: usize = 8;
const ADT_PROP_HDR: usize = size_of::<[u8; 32]>() + size_of::<u32>();
/// Bit 31 of a property's size marks a template; it is not part of the length
/// (proxyclient m1n1/adt.py: `Bytes(this.size & 0x7fffffff)`).
const ADT_PROP_LEN_MASK: u32 = 0x7fff_ffff;

/// The tree an accessor works on.
///
/// Every exported adt_*() function takes the tree as its first argument, like
/// libfdt. m1n1 passes either the global boot ADT (`adt`) or a copy of it,
/// e.g. the guest ADT the standalone runtimes build at the layout's ADT
/// address. Offsets are relative to `base`, and nothing outside
/// `[base, base + adt_get_size())` is ever read or written: a copy must hold
/// at least the boot ADT's devtree_size bytes.
#[derive(Debug, Copy, Clone)]
pub struct Tree {
    base: usize,
    end: usize,
}

impl Tree {
    /// SAFETY: `dt` must point to at least adt_get_size() readable bytes.
    unsafe fn from_c(dt: *const c_void) -> Result<Tree, AdtError> {
        if dt.is_null() {
            return Err(AdtError::BadOffset);
        }
        let base = dt as usize;
        let size = unsafe { adt_get_size() } as usize;
        match base.checked_add(size) {
            Some(end) => Ok(Tree { base, end }),
            None => Err(AdtError::BadOffset),
        }
    }

    fn contains(&self, ptr: usize, len: usize) -> bool {
        ptr >= self.base && ptr.checked_add(len).is_some_and(|e| e <= self.end)
    }

    /// Address of `offset`, which must be a valid (non-negative) offset into
    /// the tree. Error codes passed back in as offsets are rejected here.
    fn at(&self, offset: c_int) -> Result<usize, AdtError> {
        if offset < 0 {
            return Err(AdtError::BadOffset);
        }
        match self.base.checked_add(offset as usize) {
            Some(p) if p < self.end => Ok(p),
            _ => Err(AdtError::BadOffset),
        }
    }

    fn offset_of(&self, ptr: *const u8) -> c_int {
        (ptr as usize - self.base) as c_int
    }

    fn root(&self) -> Result<&'static ADTNode, AdtError> {
        ADTNode::from_ptr(*self, self.base as *const ADTNode)
    }

    fn node(&self, offset: c_int) -> Result<&'static ADTNode, AdtError> {
        ADTNode::from_ptr(*self, self.at(offset)? as *const ADTNode)
    }
}

/// An ADT node consists of a header (the part described by the struct), packed
/// key:value properties, and subnodes. Properties are always before subnodes
/// in memory.
#[repr(C)]
#[derive(Debug, Copy, Clone)]
pub struct ADTNode {
    property_count: u32,
    child_count: u32,
}

/// An ADT property is simply a collection of bytes preceded by a header which
/// denotes its name and size in bytes (exclusive of the header).
#[repr(C)]
#[derive(Debug)]
pub struct ADTProperty {
    // u8, not c_char: c_char is i8 on some hosts (tests/adt_rust_host.rs).
    name: [u8; 32],
    size: u32,
    value: [u8],
}

#[repr(C, packed(1))]
pub struct ADTSegmentRanges {
    phys: u64,
    iova: u64,
    remap: u64,
    size: u32,
    unk: u32,
}

/// Check that our address is properly aligned
fn check_ptr(ptr: usize) -> Result<(), AdtError> {
    if ptr % ADT_ALIGN != 0 {
        Err(AdtError::BadOffset)
    } else {
        Ok(())
    }
}

/// Determine if an ADT node's name is equal to some string bounded by a length.
/// This is required to match the semantics expected when doing a full ADT path
/// trace.
fn node_names_equal(a: &str, b: &str) -> bool {
    if a == b {
        return true;
    }

    if b.contains('@') && a.as_bytes().get(b.len()) == Some(&b'@') {
        return true;
    }

    false
}

fn get_cells_u8(src: &[u8]) -> u64 {
    let mut val: u64 = 0;

    for chunk in src.rchunks_exact(4) {
        val = (val << 32) | (u32::from_le_bytes(chunk.try_into().unwrap()) as u64)
    }

    val
}

/// Retrieve the register container (addr, size) of a given node at the end of
/// a node path trace.
///
/// Each addr and size is a contiguous array of u32s with `#address-cells` or
/// `#size-cells` elements. The entire `reg` property is similarly a contiguous
/// array of these containers [(addr, size), (addr, size), ...]. The `i` argument
/// is an index into this array.
pub fn get_reg_container(
    t: Tree,
    nodes: &[Option<&'static ADTNode>],
    pname: &str,
    i: i32,
) -> Result<(u64, u64), AdtError> {
    let head = t.root()?;

    // Sanity check to make sure we have at least one node in the path
    if nodes[0].is_none() {
        return Err(AdtError::BadPath);
    }

    if nodes[0].unwrap().as_ptr() == head.as_ptr() {
        return Err(AdtError::BadOffset);
    }

    if i < 0 {
        return Err(AdtError::BadValue);
    }

    let mut cursor: usize = nodes.len() - 1;

    while nodes[cursor].is_none() {
        cursor -= 1;
    }

    let mut node = nodes[cursor].unwrap();

    let mut parent = {
        if cursor > 0 {
            nodes[cursor - 1].unwrap()
        } else {
            head
        }
    };

    let mut addr_cells = parent.named_prop(t, "#address-cells")?.u32()?;

    let mut size_cells = parent.named_prop(t, "#size-cells")?.u32()?;

    if addr_cells < 1 || addr_cells > 2 || size_cells > 2 {
        return Err(AdtError::BadNCells);
    }

    let reg = node.named_prop(t, pname)?;

    if reg.len() == 0 {
        return Err(AdtError::NotFound);
    }

    // Check that the reg property is big enough to contain a reg
    // container at index i.
    let cells = (addr_cells + size_cells) as usize;
    if reg.len() < (i as usize + 1) * cells * 4 {
        return Err(AdtError::BadValue);
    }

    let entry = &reg.value[(i as usize * cells * 4)..];
    let (addr_bytes, rest) = entry.split_at(addr_cells as usize * 4);
    let size_bytes = &rest[..size_cells as usize * 4];

    let mut addr = get_cells_u8(addr_bytes);
    let size = get_cells_u8(size_bytes);

    while parent.as_ptr() != head.as_ptr() {
        cursor -= 1;
        node = parent;
        parent = {
            if cursor > 0 {
                nodes[cursor - 1].unwrap()
            } else {
                head
            }
        };

        let ranges = node.named_prop(t, "ranges")?;

        let paddr_cells = parent.named_prop(t, "#address-cells")?.u32()?;

        if paddr_cells < 1 || paddr_cells > 2 || size_cells > 2 {
            return Err(AdtError::BadNCells);
        }

        let entry_size = (4 * (paddr_cells + addr_cells + size_cells)) as usize;

        for range in ranges.value.chunks_exact(entry_size) {
            let (ca_ref, remainder) = range.split_at(4 * addr_cells as usize);
            let (pa_ref, cs_ref) = remainder.split_at(4 * paddr_cells as usize);

            let child_addr = get_cells_u8(ca_ref);
            let parent_addr = get_cells_u8(pa_ref);
            let child_size = get_cells_u8(cs_ref);

            if addr >= child_addr && (addr + size) <= (child_addr + child_size) {
                addr = addr - child_addr + parent_addr;
                break;
            }
        }

        size_cells = parent.named_prop(t, "#size-cells")?.u32()?;

        addr_cells = paddr_cells;
    }

    Ok((addr, size))
}

impl ADTNode {
    /// Check that the node pointed to is within the bounds of the ADT and
    /// has a valid property and child count
    fn check(t: Tree, ptr: *const ADTNode) -> Result<(), AdtError> {
        if !t.contains(ptr as usize, size_of::<ADTNode>()) {
            return Err(AdtError::BadOffset);
        }

        // SAFETY: the header is inside the tree (checked above).
        unsafe {
            if (*ptr).property_count > 2048
                || (*ptr).property_count == 0
                || (*ptr).child_count > 2048
            {
                Err(AdtError::BadOffset)
            } else {
                Ok(())
            }
        }
    }

    /// Returns a static reference to the ADTNode at the given address
    fn from_ptr(t: Tree, ptr: *const ADTNode) -> Result<&'static ADTNode, AdtError> {
        check_ptr(ptr as usize)?;
        ADTNode::check(t, ptr)?;

        // SAFETY: ADTNode::check() keeps the header inside the tree the caller
        // handed us; the tree itself is given to us by iBoot (or is a copy of
        // it) and assumed valid.
        unsafe { Ok(&*ptr) }
    }

    /// Get a reference to a node at a specified path, tracing the path to the
    /// desired node
    pub fn from_path_trace(
        t: Tree,
        path: &str,
        mut breadcrumbs: Option<&mut [Option<&'static ADTNode>]>,
    ) -> Result<&'static ADTNode, AdtError> {
        let mut p = path;
        let mut bc_idx: usize = 0;

        let head = t.root()?;
        let mut n = head;

        while !p.is_empty() {
            p = p.trim_start_matches('/');

            if p.is_empty() {
                break;
            }

            let (cursor, rest) = match p.find('/') {
                Some(pos) => p.split_at(pos),
                None => (p, ""),
            };

            match n.subnode_by_name(t, cursor) {
                Ok(sn) => {
                    n = sn;
                }
                Err(e) => {
                    if let Some(b) = breadcrumbs.as_mut() {
                        if bc_idx < b.len() {
                            b[bc_idx] = Some(head);
                        } else {
                            return Err(AdtError::BadPath);
                        }
                    }
                    return Err(e);
                }
            };

            if let Some(b) = breadcrumbs.as_mut() {
                if bc_idx < b.len() {
                    b[bc_idx] = Some(n);
                    bc_idx += 1;
                } else {
                    return Err(AdtError::BadPath);
                }
            }

            p = rest;
        }

        if let Some(b) = breadcrumbs.as_mut() {
            // The head terminates the trace; a path as deep as the trace
            // buffer leaves no room for it (this used to panic).
            if bc_idx < b.len() {
                b[bc_idx] = Some(head)
            } else {
                return Err(AdtError::BadPath);
            }
        }

        Ok(n)
    }

    pub fn from_path(t: Tree, path: &str) -> Result<&'static ADTNode, AdtError> {
        ADTNode::from_path_trace(t, path, None)
    }

    pub fn as_ptr(&self) -> *const u8 {
        self as *const ADTNode as *const u8
    }

    fn first_property_addr(&self) -> usize {
        // We can never have a node that does not have at least one property,
        // and that property is always at the byte immediately following the
        // node header.
        self.as_ptr() as usize + size_of::<ADTNode>()
    }

    pub fn first_property(&self, t: Tree) -> Result<&'static ADTProperty, AdtError> {
        ADTProperty::from_ptr(t, self.first_property_addr())
    }

    pub fn first_property_mut(&self, t: Tree) -> Result<&'static mut ADTProperty, AdtError> {
        ADTProperty::from_ptr_mut(t, self.first_property_addr())
    }

    /// Walk the properties at the top of the curret node's memory to arrive at
    /// the node immediately following it. This could be a child node or a sibling.
    /// Use the relevant wrappers for additional safety.
    fn next_node(&self, t: Tree) -> Result<&'static ADTNode, AdtError> {
        let mut p = self.first_property(t)?;

        // We already have the first property
        for _ in 0..self.property_count - 1 {
            p = p.next_property(t)?;
        }

        // p is the very last property of the node, so the next byte after it
        // must be a node; ADTNode::from_ptr() checks it.
        ADTNode::from_ptr(t, p.end_addr() as *const ADTNode)
    }

    /// Walk the properties at the top of the curret node's memory to arrive at
    /// the first child node of the current node
    pub fn first_child(&self, t: Tree) -> Result<&'static ADTNode, AdtError> {
        if self.child_count < 1 {
            return Err(AdtError::NotFound);
        }

        self.next_node(t)
    }

    /// Searches the node for a property with the given name, and returns it if
    /// found.
    pub fn named_prop(&self, t: Tree, name: &str) -> Result<&'static ADTProperty, AdtError> {
        let mut p = self.first_property(t)?;

        for i in 0..self.property_count {
            if p.name() == name {
                return Ok(p);
            }
            // Do not step past the last property: what follows is a node.
            if i + 1 < self.property_count {
                p = p.next_property(t)?;
            }
        }
        Err(AdtError::NotFound)
    }

    pub fn name(&self, t: Tree) -> Result<&str, AdtError> {
        self.named_prop(t, "name")?.str()
    }

    /// Searches the node for a property with the given name, and returns a mutable
    /// reference to it if found.
    pub fn named_prop_mut(
        &self,
        t: Tree,
        name: &str,
    ) -> Result<&'static mut ADTProperty, AdtError> {
        let mut p = self.first_property_mut(t)?;

        for i in 0..self.property_count {
            if p.name() == name {
                return Ok(p);
            }
            if i + 1 < self.property_count {
                p = p.next_property_mut(t)?;
            }
        }
        Err(AdtError::NotFound)
    }

    /// Returns a reference to the current node's closest sibling
    pub fn next_sibling(&self, t: Tree) -> Result<&'static ADTNode, AdtError> {
        if self.child_count < 1 {
            return self.next_node(t);
        }

        let mut c = self.first_child(t)?;

        for _ in 0..self.child_count {
            c = c.next_sibling(t)?;
        }
        Ok(c)
    }

    /// Walks the node's subnodes and searches for one with the specified name
    pub fn subnode_by_name(&self, t: Tree, name: &str) -> Result<&'static ADTNode, AdtError> {
        let mut c = self.first_child(t)?;

        for i in 0..self.child_count {
            let prop = c.named_prop(t, "name")?;
            if node_names_equal(prop.str()?, name) {
                return Ok(c);
            }
            // Do not step past the last child: it may end the tree.
            if i + 1 < self.child_count {
                c = c.next_sibling(t)?;
            }
        }
        Err(AdtError::NotFound)
    }

    pub fn is_compatible(&self, t: Tree, compatible: &str) -> Result<bool, AdtError> {
        Ok(self.named_prop(t, "compatible")?.str()?.contains(compatible))
    }
}

impl ADTProperty {
    /// Create a Rust fat pointer to the ADTProperty at ptr.
    ///
    /// We need to do this manually since we do not know the size of
    /// ADTProperty.value beforehand. The slice metadata of a struct with a
    /// trailing [u8] is the length of that trailing slice, i.e. the value
    /// length. Dereferencing the result is only sound once
    /// ADTProperty::check() has accepted ptr.
    fn fat_ptr(ptr: *const u8, len: usize) -> *mut ADTProperty {
        let sp: *const [u8] = core::ptr::slice_from_raw_parts(ptr, len);
        sp as *mut ADTProperty
    }

    /// Check that the property header and its value lie inside the tree and
    /// that the property is no bigger than 1 MB. Returns the value length.
    fn check(t: Tree, ptr: usize) -> Result<usize, AdtError> {
        if !t.contains(ptr, ADT_PROP_HDR) {
            return Err(AdtError::BadOffset);
        }

        // SAFETY: the header is inside the tree (checked above).
        let size = unsafe { core::ptr::read_unaligned((ptr + 32) as *const u32) };
        let len = size & ADT_PROP_LEN_MASK;
        if len & 0x7ff00000 != 0 || !t.contains(ptr + ADT_PROP_HDR, len as usize) {
            return Err(AdtError::BadOffset);
        }
        Ok(len as usize)
    }

    /// Returns a static reference to the ADTProperty at the given address
    fn from_ptr(t: Tree, ptr: usize) -> Result<&'static ADTProperty, AdtError> {
        check_ptr(ptr)?;
        let len = ADTProperty::check(t, ptr)?;

        // SAFETY: ADTProperty::check() keeps the header and the value inside
        // the tree.
        unsafe { Ok(&*ADTProperty::fat_ptr(ptr as *const u8, len)) }
    }

    fn from_ptr_mut(t: Tree, ptr: usize) -> Result<&'static mut ADTProperty, AdtError> {
        check_ptr(ptr)?;
        let len = ADTProperty::check(t, ptr)?;

        // SAFETY: Refer to the immutable function
        unsafe { Ok(&mut *ADTProperty::fat_ptr(ptr as *const u8, len)) }
    }

    pub fn as_ptr(&self) -> *const u8 {
        self as *const ADTProperty as *const u8
    }

    /// Value length in bytes (the template flag masked off).
    pub fn len(&self) -> usize {
        self.value.len()
    }

    /// Address of the byte after this property's padded value.
    fn end_addr(&self) -> usize {
        self.as_ptr() as usize + ADT_PROP_HDR + ((self.len() + (ADT_ALIGN - 1)) & !(ADT_ALIGN - 1))
    }

    pub fn next_property(&self, t: Tree) -> Result<&'static ADTProperty, AdtError> {
        // If the calculated address does not point to a property inside the
        // tree, ADTProperty::from_ptr() will catch it.
        ADTProperty::from_ptr(t, self.end_addr())
    }

    pub fn next_property_mut(&self, t: Tree) -> Result<&'static mut ADTProperty, AdtError> {
        ADTProperty::from_ptr_mut(t, self.end_addr())
    }

    pub fn name(&self) -> &str {
        match CStr::from_bytes_until_nul(&self.name) {
            Ok(cs) => cs.to_str().unwrap_or(""),
            Err(_) => "",
        }
    }

    pub fn str(&self) -> Result<&str, AdtError> {
        match CStr::from_bytes_until_nul(&self.value) {
            Ok(cs) => match cs.to_str() {
                Ok(s) => Ok(s),
                Err(_e) => Err(AdtError::BadValue),
            },
            Err(_e) => Err(AdtError::BadValue),
        }
    }

    pub fn set(&mut self, val: &[u8]) -> Result<usize, AdtError> {
        if val.len() != self.len() {
            return Err(AdtError::BadLength);
        }

        self.value.copy_from_slice(val);
        Ok(self.len())
    }

    /// Copy an ADTProperty's value to a preallocated buffer of exactly
    /// `len` bytes. Nothing is written unless the value is exactly that long.
    pub fn copy_raw(&self, ptr: usize, len: usize) -> Result<usize, AdtError> {
        if len != self.len() {
            return Err(AdtError::BadLength);
        }

        // SAFETY: Callers are reponsible for allocating len bytes at ptr,
        // and we never reach this code if we aren't already certain that we are
        // a valid property
        unsafe {
            core::ptr::copy_nonoverlapping(self.value.as_ptr(), ptr as *mut u8, len);
        }

        Ok(len)
    }

    pub fn u32(&self) -> Result<u32, AdtError> {
        if self.len() != 4 {
            return Err(AdtError::BadLength);
        }

        Ok(u32::from_ne_bytes(self.value[..4].try_into().unwrap()))
    }
}

unsafe extern "C" {
    unsafe fn adt_get_size() -> c_uint;
}

/// Run `f` on the tree at `dt`, mapping errors to their (negative) codes.
unsafe fn with_tree<F: FnOnce(Tree) -> Result<c_int, AdtError>>(dt: *const c_void, f: F) -> c_int {
    match unsafe { Tree::from_c(dt) }.and_then(f) {
        Ok(v) => v,
        Err(e) => e as c_int,
    }
}

/// Run `f` on the tree at `dt`; null on any error.
unsafe fn with_tree_ptr<F: FnOnce(Tree) -> Result<*const c_void, AdtError>>(
    dt: *const c_void,
    f: F,
) -> *const c_void {
    match unsafe { Tree::from_c(dt) }.and_then(f) {
        Ok(v) => v,
        Err(_) => core::ptr::null(),
    }
}

unsafe fn c_str<'a>(s: *const c_char) -> Result<&'a str, AdtError> {
    if s.is_null() {
        return Err(AdtError::BadValue);
    }
    unsafe { CStr::from_ptr(s) }
        .to_str()
        .map_err(|_| AdtError::BadValue)
}

#[no_mangle]
pub unsafe extern "C" fn adt_check_header(dt: *const c_void) -> c_int {
    unsafe { with_tree(dt, |t| t.root().map(|_| 0)) }
}

#[no_mangle]
pub unsafe extern "C" fn adt_first_property_offset(dt: *const c_void, offset: c_int) -> c_int {
    unsafe {
        with_tree(dt, |t| {
            Ok(t.offset_of(t.node(offset)?.first_property(t)?.as_ptr()))
        })
    }
}

#[no_mangle]
pub unsafe extern "C" fn adt_first_child_offset(dt: *const c_void, offset: c_int) -> c_int {
    unsafe { with_tree(dt, |t| Ok(t.offset_of(t.node(offset)?.first_child(t)?.as_ptr()))) }
}

/// ADT_FOREACH_CHILD() also calls this on the last child and discards the
/// result, so an error code is returned (not a panic) when no valid node
/// follows.
#[no_mangle]
pub unsafe extern "C" fn adt_next_sibling_offset(dt: *const c_void, offset: c_int) -> c_int {
    unsafe { with_tree(dt, |t| Ok(t.offset_of(t.node(offset)?.next_sibling(t)?.as_ptr()))) }
}

/// 0 for an invalid node, so ADT_FOREACH_CHILD() never iterates over one.
#[no_mangle]
pub unsafe extern "C" fn adt_get_child_count(dt: *const c_void, offset: c_int) -> c_int {
    match unsafe { Tree::from_c(dt) }.and_then(|t| t.node(offset)) {
        Ok(n) => n.child_count as c_int,
        Err(_) => 0,
    }
}

#[no_mangle]
pub unsafe extern "C" fn adt_get_property_count(dt: *const c_void, offset: c_int) -> c_int {
    match unsafe { Tree::from_c(dt) }.and_then(|t| t.node(offset)) {
        Ok(n) => n.property_count as c_int,
        Err(_) => 0,
    }
}

#[no_mangle]
pub unsafe extern "C" fn adt_get_property_by_offset(
    dt: *const c_void,
    offset: c_int,
) -> *const c_void {
    unsafe {
        with_tree_ptr(dt, |t| {
            Ok(ADTProperty::from_ptr(t, t.at(offset)?)?.as_ptr() as *const c_void)
        })
    }
}

#[no_mangle]
pub unsafe extern "C" fn adt_get_property(
    dt: *const c_void,
    offset: c_int,
    name: *const c_char,
) -> *const c_void {
    unsafe {
        with_tree_ptr(dt, |t| {
            let strname = c_str(name)?;
            Ok(t.node(offset)?.named_prop(t, strname)?.as_ptr() as *const c_void)
        })
    }
}

#[no_mangle]
pub unsafe extern "C" fn adt_getprop(
    dt: *const c_void,
    offset: c_int,
    name: *const c_char,
    lenp: *mut c_uint,
) -> *const c_void {
    unsafe {
        with_tree_ptr(dt, |t| {
            let strname = c_str(name)?;
            let p = t.node(offset)?.named_prop(t, strname)?;

            if !lenp.is_null() {
                *lenp = p.len() as u32;
            }

            Ok(p.value.as_ptr() as *const c_void)
        })
    }
}

#[no_mangle]
pub unsafe extern "C" fn adt_getprop_by_offset(
    dt: *const c_void,
    offset: c_int,
    namep: *mut *const c_char,
    lenp: *mut c_uint,
) -> *const c_void {
    unsafe {
        with_tree_ptr(dt, |t| {
            let p = ADTProperty::from_ptr(t, t.at(offset)?)?;

            if !namep.is_null() {
                *namep = p.name.as_ptr() as *const c_char;
            }

            if !lenp.is_null() {
                *lenp = p.len() as u32;
            }

            Ok(p.value.as_ptr() as *const c_void)
        })
    }
}

/// Overwrites an existing property of exactly `len` bytes in the tree at `dt`
/// (the boot ADT or a writable copy of it, e.g. a guest ADT).
#[no_mangle]
pub unsafe extern "C" fn adt_setprop(
    dt: *mut c_void,
    offset: c_int,
    name: *const c_char,
    val: *const c_void,
    len: c_size_t,
) -> c_int {
    unsafe {
        with_tree(dt, |t| {
            let strname = c_str(name)?;
            if val.is_null() && len != 0 {
                return Err(AdtError::BadValue);
            }
            let p = t.node(offset)?.named_prop_mut(t, strname)?;
            if len != p.len() {
                return Err(AdtError::BadLength);
            }
            let buf: &[u8] = if len == 0 {
                &[]
            } else {
                core::slice::from_raw_parts(val as *const u8, len)
            };
            Ok(p.set(buf)? as c_int)
        })
    }
}

#[no_mangle]
pub unsafe extern "C" fn adt_subnode_offset(
    dt: *const c_void,
    offset: c_int,
    name: *const c_char,
) -> c_int {
    unsafe {
        with_tree(dt, |t| {
            let strname = c_str(name)?;
            Ok(t.offset_of(t.node(offset)?.subnode_by_name(t, strname)?.as_ptr()))
        })
    }
}

#[no_mangle]
pub unsafe extern "C" fn adt_is_compatible(
    dt: *const c_void,
    offset: c_int,
    compat: *const c_char,
) -> bool {
    // A node without a "compatible" property is simply not compatible, as in the
    // C implementation. Panicking here aborted the T8122 HPM walk over /arm-io
    // (EXP-20261106-017).
    unsafe {
        with_tree(dt, |t| {
            let strcompat = c_str(compat)?;
            Ok(t.node(offset)?.is_compatible(t, strcompat)? as c_int)
        }) == 1
    }
}

#[no_mangle]
pub unsafe extern "C" fn adt_get_name(dt: *const c_void, offset: c_int) -> *const c_char {
    unsafe {
        with_tree_ptr(dt, |t| Ok(t.node(offset)?.name(t)?.as_ptr() as *const c_void))
            as *const c_char
    }
}

/// Copies a property of exactly `len` bytes to `out`. A property of any
/// other length is an error and nothing is written (the C implementation
/// checked the length before its memcpy; the Rust port copied the whole
/// value first and so overran a smaller `out`).
#[no_mangle]
pub unsafe extern "C" fn adt_getprop_copy(
    dt: *const c_void,
    offset: c_int,
    name: *const c_char,
    out: *mut c_void,
    len: c_size_t,
) -> c_int {
    unsafe {
        with_tree(dt, |t| {
            let strname = c_str(name)?;
            let p = t.node(offset)?.named_prop(t, strname)?;
            if out.is_null() && len != 0 {
                return Err(AdtError::BadValue);
            }
            Ok(p.copy_raw(out as usize, len)? as c_int)
        })
    }
}

#[no_mangle]
pub unsafe extern "C" fn adt_path_offset_trace(
    dt: *const c_void,
    path: *const c_char,
    offsets: *mut i32,
) -> c_int {
    unsafe {
        with_tree(dt, |t| {
            let strpath = c_str(path)?;

            // We don't know how deep the path will be, but we do know that it
            // can't be deeper than 8 nodes
            let mut refs: [Option<&'static ADTNode>; ADT_MAX_DEPTH] = [None; ADT_MAX_DEPTH];

            let n = ADTNode::from_path_trace(t, strpath, Some(&mut refs))?;
            if !offsets.is_null() {
                for (i, &r) in refs.iter().enumerate() {
                    if let Some(r) = r {
                        *offsets.add(i) = t.offset_of(r.as_ptr());
                    }
                }
            }
            Ok(t.offset_of(n.as_ptr()))
        })
    }
}

#[no_mangle]
pub unsafe extern "C" fn adt_path_offset(dt: *const c_void, path: *const c_char) -> c_int {
    unsafe {
        with_tree(dt, |t| {
            let strpath = c_str(path)?;
            Ok(t.offset_of(ADTNode::from_path(t, strpath)?.as_ptr()))
        })
    }
}

#[no_mangle]
pub unsafe extern "C" fn adt_get_reg(
    dt: *const c_void,
    offsets: *mut i32,
    prop: *const c_char,
    i: c_int,
    paddr: *mut u64,
    psize: *mut u64,
) -> c_int {
    unsafe {
        with_tree(dt, |t| {
            let strname = c_str(prop)?;
            let mut n_offs: usize = 0;
            let mut refs: [Option<&'static ADTNode>; ADT_MAX_DEPTH] = [None; ADT_MAX_DEPTH];

            if offsets.is_null() || *offsets == 0 {
                return Err(AdtError::BadOffset);
            }

            // Unlike adt_path_offset_trace(), we need to know the exact
            // number of nodes in the path (a trace ends with the root, 0).
            while *offsets.add(n_offs) != 0 {
                if n_offs == ADT_MAX_DEPTH {
                    return Err(AdtError::BadPath);
                }
                refs[n_offs] = Some(t.node(*offsets.add(n_offs))?);
                n_offs += 1;
            }

            let (a, s) = get_reg_container(t, &refs, strname, i)?;
            if !paddr.is_null() {
                *paddr = a;
            }
            if !psize.is_null() {
                *psize = s;
            }
            Ok(0)
        })
    }
}
