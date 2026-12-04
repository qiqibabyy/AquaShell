const payload = @embedFile("setup_payload");

extern fn as_setup_entry() c_int;

pub export fn as_setup_payload_data(out_size: *usize) [*]const u8 {
    out_size.* = payload.len;
    return payload.ptr;
}

pub fn main() u8 {
    const rc = as_setup_entry();
    return if (rc == 0) 0 else 1;
}
