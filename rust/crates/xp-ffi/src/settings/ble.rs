//! BLE shares the root of settings.json with the main settings schema.
use super::{cbytes, JsonOps, JsonPath, JsonQuery as Q, JsonWrite as W};
use crate::ble::{copy_string, valid, Config, RemoteTable};
use core::ffi::CStr;

unsafe fn write_text(doc: &JsonOps, p: &JsonPath, v: *const u8) {
    (doc.put)(doc.ctx, p, W::BorrowedString as u32, 0, cbytes(v));
}
#[no_mangle]
pub unsafe extern "C" fn xp_store_ble_write(c: &Config, j: &JsonOps) {
    j.root_put(c"blePageTurnerEnabled", W::Number, c.enabled.into());
    j.root_put(c"blePick", W::Number, (c.pick != 0).into());
    write_text(j, &JsonPath::root(c"blePeerAddr"), c.peer_addr.as_ptr());
    write_text(j, &JsonPath::root(c"blePeerName"), c.peer_name.as_ptr());
    j.root_put(c"blePrevKeyUsage", W::Number, c.prev_key_usage.into());
    j.root_put(c"bleNextKeyUsage", W::Number, c.next_key_usage.into());
    if c.remote_count == 0 {
        return;
    }
    let root = JsonPath::root(c"bleRemotes");
    j.put(&root, W::Array, 0);
    for (i, remote) in c.remotes.iter().take(c.remote_count.into()).enumerate() {
        write_text(j, &root.field(i, c"addr"), remote.addr.as_ptr());
        let mut bindings = root.field(i, c"binds");
        j.put(&bindings, W::Array, 0);
        for (k, &binding) in remote.bindings.iter().take(remote.count.into()).enumerate() {
            bindings.subindex = k;
            j.put(&bindings, W::Number, binding.into());
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn xp_store_ble_read(c: &mut Config, j: &JsonOps) -> bool {
    let byte = |key: &'static CStr, default: u8| j.root_num(key, Q::U8, default.into()) as u8;
    c.enabled = (byte(c"blePageTurnerEnabled", 0) != 0).into();
    c.pick = (byte(c"blePick", 1) != 0).into();
    copy_string(&mut c.peer_addr, j.root_text(c"blePeerAddr").data);
    copy_string(&mut c.peer_name, j.root_text(c"blePeerName").data);
    c.prev_key_usage = byte(c"blePrevKeyUsage", 0);
    c.next_key_usage = byte(c"bleNextKeyUsage", 0);
    c.remote_count = 0;
    let root = JsonPath::root(c"bleRemotes");
    for i in 0..j.num(&root, Q::ArraySize, 0) as usize {
        if c.remote_count as usize == c.remotes.len() {
            break;
        }
        let addr = j.text(&root.field(i, c"addr"));
        if addr.len == 0 {
            continue;
        }
        let mut remote = RemoteTable::default();
        copy_string(&mut remote.addr, addr.data);
        let mut p = root.field(i, c"binds");
        for k in 0..j.num(&p, Q::ArraySize, 0) as usize {
            if remote.count as usize == remote.bindings.len() {
                break;
            }
            p.subindex = k;
            let n = j.num(&p, Q::U32, 0) as u32;
            if valid(n) {
                remote.bindings[remote.count as usize] = n;
                remote.count += 1;
            }
        }
        c.remotes[c.remote_count as usize] = remote;
        c.remote_count += 1;
    }
    j.root_num(c"blePageTurnerEnabled", Q::Null, 0) == 0
}
