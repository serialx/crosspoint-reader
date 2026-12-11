//! Relay/crypto validation and response policy over synchronous platform leaves.
use super::{c_bytes, component, Output, Request, Services, Span};
use crate::json::Value;
use core::ffi::{c_char, c_void, CStr};
use xp_core::json::reader::{Error, Kind};

#[repr(C)]
pub struct Rpc {
    pub(super) files: *const Services,
    send: unsafe extern "C" fn(*mut c_void, u16, *const c_char),
    pub(super) release: unsafe extern "C" fn(*mut c_void, bool),
}
#[repr(C)]
#[derive(Clone, Copy)]
pub(super) struct Header {
    pub(super) name: Span,
    pub(super) value: Span,
}
#[repr(C)]
pub struct Relay {
    request: *const Rpc,
    prepare: unsafe extern "C" fn(*mut c_void, Span, Span, Span),
    suspend: unsafe extern "C" fn(*mut c_void, bool),
    request_tls: unsafe extern "C" fn(*mut c_void, usize) -> i32,
    header_count: unsafe extern "C" fn(*mut c_void) -> usize,
    header: unsafe extern "C" fn(*mut c_void, usize) -> Header,
    request_header: unsafe extern "C" fn(*mut c_void, Header),
    respond: unsafe extern "C" fn(
        *mut c_void,
        i32,
        *const c_char,
        *const c_char,
        u16,
        *const c_char,
        Span,
    ),
}
pub(super) struct RpcRequest<'a> {
    pub(super) r: Request<'a>,
    pub(super) s: &'a Rpc,
}
impl RpcRequest<'_> {
    pub(super) fn begin(&self) -> Option<Value<'_>> {
        if self.r.flags() & 32 == 0 {
            self.r.send(403, b"plugin system disabled");
            return None;
        }
        let body = unsafe { (self.r.services.argument)(self.r.ctx, c"plain".as_ptr()) };
        if body.data.is_null() {
            self.send(400, c"{\"error\":\"missing body\"}");
            return None;
        }
        let root = Value::parse(unsafe { body.bytes() }, xp_core::json::reader::MAX_DEPTH).ok();
        if root.is_none() {
            self.send(400, c"{\"error\":\"bad json\"}");
        }
        root
    }
    pub(super) fn headers(
        &self,
        root: Value<'_>,
        sink: unsafe extern "C" fn(*mut c_void, Header),
    ) -> bool {
        root.member(b"headers")
            .unique_members(|k, v| {
                let name = k.decoded()?;
                let value = v.string_or_empty().map_err(|_| Error::Sink)?;
                unsafe {
                    sink(
                        self.r.ctx,
                        Header {
                            name: Span::new(c_bytes(&name)),
                            value: Span::new(c_bytes(&value)),
                        },
                    )
                };
                Ok(())
            })
            .is_ok()
    }
    pub(super) fn send(&self, code: u16, body: &CStr) {
        unsafe { (self.s.send)(self.r.ctx, code, body.as_ptr()) }
    }
}
/// # Safety
/// The descriptor and its context remain valid for the call. Callbacks cannot reenter.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn xp_web_relay(ctx: *mut c_void, services: *const Relay) {
    let Some(s) = (unsafe { services.as_ref() }) else {
        return;
    };
    let Some(rpc) = (unsafe { s.request.as_ref() }) else {
        return;
    };
    let Some(files) = (unsafe { rpc.files.as_ref() }) else {
        return;
    };
    let r = RpcRequest {
        r: Request {
            ctx,
            services: files,
        },
        s: rpc,
    };
    {
        let Some(root) = r.begin() else {
            return;
        };
        let [Ok(plugin), Ok(url), Ok(method), Ok(body)] =
            [b"plugin".as_slice(), b"url", b"method", b"body"]
                .map(|k| root.member(k).string_or_empty())
        else {
            r.send(503, c"{\"error\":\"out of memory\"}");
            return;
        };
        if !component(c_bytes(&plugin)) || c_bytes(&url).is_empty() {
            r.send(400, c"{\"error\":\"missing plugin/url\"}");
            return;
        }
        if !r.headers(root, s.request_header) {
            r.send(503, c"{\"error\":\"out of memory\"}");
            return;
        }
        let method = if root.member(b"method").kind == Kind::String {
            c_bytes(&method)
        } else {
            b"GET"
        };
        unsafe {
            (s.prepare)(
                ctx,
                Span::new(c_bytes(&url)),
                Span::new(method),
                Span::new(c_bytes(&body)),
            );
        }
    }
    unsafe {
        (rpc.release)(ctx, true);
        (s.suspend)(ctx, true);
    }
    let status = unsafe { (s.request_tls)(ctx, 32 * 1024) };
    if status < 0 {
        r.send(
            502,
            c"{\"error\":\"relay failed; large bodies need /api/fetch\"}",
        );
    } else {
        let mut headers = super::Text::new(b"[");
        let count = unsafe { (s.header_count)(ctx) };
        for index in 0..count {
            headers = headers.and_then(|mut out| {
                let h = unsafe { (s.header)(ctx, index) };
                out.append(if index == 0 { b"[" } else { b",[" })?;
                out.quoted(unsafe { h.name.bytes() })?;
                out.append(b",")?;
                out.quoted(unsafe { h.value.bytes() })?;
                out.append(b"]")?;
                Ok(out)
            });
        }
        let mut headers = match headers {
            Ok(h) => h,
            Err(()) => {
                r.send(503, c"{\"error\":\"out of memory\"}");
                unsafe {
                    (s.suspend)(ctx, false);
                }
                return;
            }
        };
        if headers.append(b"]").is_err() {
            r.send(503, c"{\"error\":\"out of memory\"}");
            unsafe {
                (s.suspend)(ctx, false);
            }
            return;
        }
        unsafe {
            (s.respond)(
                ctx,
                status,
                c"X-Relay-Status".as_ptr(),
                c"X-Relay-Headers".as_ptr(),
                200,
                c"application/octet-stream".as_ptr(),
                Span::new(headers.bytes()),
            );
        }
    }
    unsafe {
        (s.suspend)(ctx, false);
    }
}

#[repr(u32)]
#[derive(Clone, Copy)]
enum Op {
    Random,
    Sha1,
    Sha256,
    AesEncrypt,
    AesDecrypt,
    RsaPrivate,
    RsaGenerate,
    RsaPublic,
    RsaSign,
    Pkcs12,
}
#[repr(C)]
pub struct Crypto {
    request: *const Rpc,
    initialize: unsafe extern "C" fn(*mut c_void),
    allocate: unsafe extern "C" fn(*mut c_void, u32, usize) -> *mut u8,
    decode: unsafe extern "C" fn(Span, *mut u8, usize) -> i32,
    call: unsafe extern "C" fn(*mut c_void, u32, Span, Span, Span, *mut u8, usize) -> isize,
    output: unsafe extern "C" fn(*mut c_void, u32) -> Span,
    last_error: unsafe extern "C" fn(*mut c_void) -> Span,
    password: unsafe extern "C" fn(*mut c_void, Span),
    encode: unsafe extern "C" fn(*mut c_void, Span, *mut Span) -> bool,
    clear: unsafe extern "C" fn(*mut c_void),
    oom: unsafe extern "C" fn(*mut c_void, *const c_char),
}
const EMPTY: Span = Span {
    data: b"".as_ptr(),
    len: 0,
};
struct CryptoRequest<'a> {
    r: RpcRequest<'a>,
    s: &'a Crypto,
    encode_failed: bool,
    output: super::json_output::Object,
}
type CryptoResult = core::result::Result<(), &'static CStr>;
impl CryptoRequest<'_> {
    fn oom(&self, reason: &CStr) {
        unsafe {
            (self.s.oom)(self.r.r.ctx, reason.as_ptr());
        }
        self.r.send(503, c"{\"error\":\"out of memory\"}");
    }

    fn decode(&self, root: Value, field: &CStr, slot: u32, oom: &mut bool) -> Span {
        let Ok(bytes) = root.member(field.to_bytes()).string_or_empty() else {
            *oom = true;
            return EMPTY;
        };
        let bytes = c_bytes(&bytes);
        if bytes.is_empty() || bytes.len() > 64 * 1024 {
            return EMPTY;
        }
        let capacity = bytes.len() * 3 / 4 + 3;
        let data = unsafe { (self.s.allocate)(self.r.r.ctx, slot, capacity) };
        if data.is_null() {
            *oom = true;
            return EMPTY;
        }
        let n = unsafe { (self.s.decode)(Span::new(bytes), data, capacity) };
        Span {
            data,
            len: if n < 0 { 0 } else { n as usize },
        }
    }
    fn allocate(
        &self,
        size: usize,
        reason: &'static CStr,
    ) -> core::result::Result<*mut u8, &'static CStr> {
        let data = unsafe { (self.s.allocate)(self.r.r.ctx, 3, size) };
        if data.is_null() && size != 0 {
            Err(reason)
        } else {
            Ok(data)
        }
    }
    fn call(&self, op: Op, a: Span, b: Span, data: Span, out: *mut u8, capacity: usize) -> isize {
        unsafe { (self.s.call)(self.r.r.ctx, op as u32, a, b, data, out, capacity) }
    }
    fn encoded(&mut self, key: &CStr, bytes: Span) {
        let mut encoded = EMPTY;
        self.encode_failed |= !unsafe { (self.s.encode)(self.r.r.ctx, bytes, &mut encoded) }
            || self
                .output
                .text(key.to_bytes(), unsafe { encoded.bytes() })
                .is_err();
    }
    fn error(&mut self, text: &CStr) {
        self.encode_failed |= self.output.text(b"error", text.to_bytes()).is_err();
    }
    fn detail(&mut self, prefix: &[u8], suffix: &[u8]) {
        let detail = unsafe { (self.s.last_error)(self.r.r.ctx).bytes() };
        self.encode_failed |= self
            .output
            .parts(b"error", &[prefix, detail, suffix])
            .is_err();
    }
    fn outputs(&mut self, first: &CStr, second: &CStr) {
        for (i, key) in [first, second].iter().enumerate() {
            self.encoded(key, unsafe { (self.s.output)(self.r.r.ctx, i as u32) });
        }
    }
    #[inline(never)]
    fn execute(&mut self, root: Value) -> CryptoResult {
        let op = root.member(b"op").string_or_empty().map_err(|_| c"input")?;
        let op = c_bytes(&op);
        let mut oom = false;
        match op {
            b"random" => {
                let n = {
                    root.member(b"len")
                        .integer()
                        .and_then(|n| i32::try_from(n).ok())
                        .unwrap_or(16)
                }
                .clamp(0, 4096) as usize;
                let out = self.allocate(n, c"random output")?;
                if n != 0 {
                    self.call(Op::Random, EMPTY, EMPTY, EMPTY, out, n);
                }
                self.encoded(c"data", Span { data: out, len: n });
            }
            b"sha1" | b"sha256" => {
                let operation = if op == b"sha1" { Op::Sha1 } else { Op::Sha256 };
                let n = if op == b"sha1" { 20 } else { 32 };
                let data = self.decode(root, c"data", 0, &mut oom);
                if oom {
                    return Err(c"input");
                }
                let mut hash = [0; 32];
                self.call(operation, EMPTY, EMPTY, data, hash.as_mut_ptr(), n);
                self.encoded(c"data", Span::new(&hash[..n]));
            }
            b"aesenc" | b"aesdec" => {
                let encrypt = op == b"aesenc";
                let key = self.decode(root, c"key", 0, &mut oom);
                let iv = self.decode(root, c"iv", 1, &mut oom);
                let data = self.decode(root, c"data", 2, &mut oom);
                if oom {
                    return Err(c"input");
                }
                if key.len != 16 || iv.len != 16 {
                    self.error(c"key/iv must be 16 bytes");
                } else if encrypt {
                    let n = (data.len / 16 + 1) * 16;
                    // Both allocations are attempted before checking either, as in C++.
                    let out = unsafe { (self.s.allocate)(self.r.r.ctx, 3, n) };
                    if !out.is_null() {
                        unsafe {
                            core::ptr::copy_nonoverlapping(data.data, out, data.len);
                            core::ptr::write_bytes(
                                out.add(data.len),
                                (n - data.len) as u8,
                                n - data.len,
                            );
                        }
                    }
                    let result = self.call(Op::AesEncrypt, key, iv, data, out, n);
                    if result == -2 {
                        return Err(c"AES output");
                    }
                    if result >= 0 {
                        self.encoded(c"data", Span { data: out, len: n });
                    } else {
                        self.error(c"aesenc failed");
                    }
                } else if !data.len.is_multiple_of(16) {
                    self.error(c"data not block-aligned");
                } else {
                    let out = self.allocate(data.len, c"AES output")?;
                    let mut empty = 0;
                    let out = if data.len == 0 { &mut empty } else { out };
                    if self.call(Op::AesDecrypt, key, iv, data, out, data.len) >= 0 {
                        self.encoded(
                            c"data",
                            Span {
                                data: out,
                                len: data.len,
                            },
                        );
                    } else {
                        self.error(c"aesdec failed");
                    }
                }
            }
            b"rsadec" | b"pubencrypt" => {
                let private = op == b"rsadec";
                let key = self.decode(
                    root,
                    if private { c"private" } else { c"cert" },
                    0,
                    &mut oom,
                );
                let data = self.decode(root, c"data", 1, &mut oom);
                if oom {
                    return Err(c"input");
                }
                let out = self.allocate(512, c"RSA output")?;
                let n = self.call(
                    if private {
                        Op::RsaPrivate
                    } else {
                        Op::RsaPublic
                    },
                    key,
                    EMPTY,
                    data,
                    out,
                    512,
                );
                if n > 0 || (!private && n == 0) {
                    self.encoded(
                        c"data",
                        Span {
                            data: out,
                            len: n as usize,
                        },
                    );
                } else if private {
                    self.error(c"rsadec failed");
                } else {
                    let mut bytes = [0; 64];
                    let mut suffix = Output::new(&mut bytes);
                    suffix.add(b" (cert ");
                    suffix.number(key.len);
                    suffix.add(b"B, data ");
                    suffix.number(data.len);
                    suffix.add(b"B)");
                    self.detail(b"pubencrypt failed: ", suffix.bytes());
                }
            }
            b"keygen" => {
                if self.call(
                    Op::RsaGenerate,
                    EMPTY,
                    EMPTY,
                    EMPTY,
                    core::ptr::null_mut(),
                    0,
                ) >= 0
                {
                    self.outputs(c"public", c"private");
                } else {
                    self.detail(b"keygen failed: ", b"");
                }
            }
            b"sign" => {
                let key = self.decode(root, c"private", 0, &mut oom);
                let hash = self.decode(root, c"hash", 1, &mut oom);
                if oom {
                    return Err(c"input");
                }
                if hash.len != 20 {
                    self.error(c"hash must be 20 bytes");
                } else {
                    self.sign(key, hash);
                }
            }
            b"pkcs12" => {
                let data = self.decode(root, c"data", 0, &mut oom);
                if oom {
                    return Err(c"input");
                }
                unsafe {
                    let password = root
                        .member(b"password")
                        .string_or_empty()
                        .map_err(|_| c"input")?;
                    (self.s.password)(self.r.r.ctx, Span::new(c_bytes(&password)));
                    (self.r.s.release)(self.r.r.ctx, false);
                }
                if data.len == 0 {
                    self.error(c"pkcs12 failed: bundle missing, invalid, or out of memory");
                } else if self.call(Op::Pkcs12, EMPTY, EMPTY, data, core::ptr::null_mut(), 0) >= 0 {
                    self.outputs(c"key", c"cert");
                } else {
                    self.detail(b"pkcs12 failed: ", b"");
                }
            }
            _ => self.error(c"unknown op"),
        }
        Ok(())
    }
    #[inline(never)]
    fn sign(&mut self, key: Span, hash: Span) {
        let mut signature = [0; 128];
        if self.call(
            Op::RsaSign,
            key,
            EMPTY,
            hash,
            signature.as_mut_ptr(),
            signature.len(),
        ) >= 0
        {
            self.encoded(c"data", Span::new(&signature));
        } else {
            self.error(c"sign failed");
        }
    }
}
/// # Safety
/// Services and context are exclusively loaned until return; no callback reentry.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn xp_web_crypto(ctx: *mut c_void, services: *const Crypto) {
    let Some(s) = (unsafe { services.as_ref() }) else {
        return;
    };
    let Some(rpc) = (unsafe { s.request.as_ref() }) else {
        return;
    };
    let Some(files) = (unsafe { rpc.files.as_ref() }) else {
        return;
    };
    let mut c = CryptoRequest {
        r: RpcRequest {
            r: Request {
                ctx,
                services: files,
            },
            s: rpc,
        },
        s,
        encode_failed: false,
        output: super::json_output::Object::default(),
    };
    let r = RpcRequest {
        r: Request {
            ctx,
            services: files,
        },
        s: rpc,
    };
    let Some(root) = r.begin() else {
        return;
    };
    unsafe {
        (s.initialize)(ctx);
    }
    if let Err(reason) = c.execute(root) {
        c.oom(reason);
        return;
    }
    unsafe {
        (s.clear)(ctx);
    }
    if c.encode_failed {
        c.oom(c"response");
        return;
    }
    match c.output.finish() {
        Ok(bytes) => unsafe {
            (files.send)(ctx, 200, c"application/json".as_ptr(), Span::new(bytes))
        },
        Err(()) => c.oom(c"response"),
    }
}
