/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause)
 * Portable word-I/O SPSC mailbox. See protocol.md before writing a backend.
 * One externally serialized kernel context per endpoint, not per open file.
 */
#ifndef ET_TRANSPORTS_MXPACKET_CORE_H
#define ET_TRANSPORTS_MXPACKET_CORE_H
#include "api.h"

struct mxp {
    struct mxp_ops ops;
    void *cookie;
    enum mxp_role role;
    mxp_u32 attached, local_state, peer_state, ready;
    struct mxp_id firmware_id, host_nonce, guest_boot_id, local_id;
    mxp_u32 tx_head, rx_tail, peer_head, peer_tail;
    mxp_u32 tx_free, rx_used, tx_sequence, rx_sequence;
    struct mxp_diag diag;
    mxp_u8 scratch[MXP_MAX_RECORD];
};

static inline mxp_u32 mxp_rd(struct mxp *p, mxp_u32 off)
{ return p->ops.read32(p->cookie, off); }
static inline void mxp_wr(struct mxp *p, mxp_u32 off, mxp_u32 word)
{ p->ops.write32(p->cookie, off, word); }
static inline void mxp_order(struct mxp *p)
{ p->ops.order(p->cookie); }
static inline void mxp_drain(struct mxp *p)
{ p->ops.drain(p->cookie); }
static inline int mxp_id_equal(const struct mxp_id *a, const struct mxp_id *b)
{
    return a->word[0] == b->word[0] && a->word[1] == b->word[1] &&
           a->word[2] == b->word[2] && a->word[3] == b->word[3];
}
static inline int mxp_id_nonzero(const struct mxp_id *a)
{ return (a->word[0] | a->word[1] | a->word[2] | a->word[3]) != 0; }
static inline struct mxp_id mxp_read_id(struct mxp *p, mxp_u32 off)
{
    struct mxp_id id;
    mxp_u32 i;
    for (i = 0; i < 4; ++i) id.word[i] = mxp_rd(p, off + i * 4);
    return id;
}
static inline void mxp_write_id(struct mxp *p, mxp_u32 off,
                                const struct mxp_id *id)
{
    mxp_u32 i;
    for (i = 0; i < 4; ++i) mxp_wr(p, off + i * 4, id->word[i]);
}
static inline mxp_u32 mxp_own_state_off(const struct mxp *p)
{ return p->role == MXP_HOST ? MXP_H_STATE : MXP_G_STATE; }
static inline mxp_u32 mxp_distance(mxp_u32 head, mxp_u32 tail)
{ return (head + MXP_RING_BYTES - tail) % MXP_RING_BYTES; }
static inline int mxp_offset_valid(mxp_u32 off)
{ return off < MXP_RING_BYTES && (off & 3u) == 0; }
static inline mxp_u32 mxp_record_bytes(mxp_u32 length)
{ return MXP_HEADER_BYTES + ((length + 3u) & ~3u); }
static inline void mxp_put_le32(mxp_u8 *dst, mxp_u32 word)
{
    mxp_u32 i;
    for (i = 0; i < 4; ++i) dst[i] = (mxp_u8)(word >> (i * 8));
}
static inline mxp_u32 mxp_get_le32(const mxp_u8 *src)
{
    return (mxp_u32)src[0] | ((mxp_u32)src[1] << 8) |
           ((mxp_u32)src[2] << 16) | ((mxp_u32)src[3] << 24);
}
static inline mxp_u32 mxp_crc_byte(mxp_u32 crc, mxp_u8 byte)
{
    /* Reflected CRC32C (MXP_CRC32C_POLY), eight bit steps per entry.
     * Immutable, byte-indexed numeric words: no native-endian loads, ISA
     * requirements, dynamic initialization or shared mutable state.
     */
    static const mxp_u32 table[256] = {
        0x00000000u, 0xf26b8303u, 0xe13b70f7u, 0x1350f3f4u, 0xc79a971fu, 0x35f1141cu, 0x26a1e7e8u, 0xd4ca64ebu,
        0x8ad958cfu, 0x78b2dbccu, 0x6be22838u, 0x9989ab3bu, 0x4d43cfd0u, 0xbf284cd3u, 0xac78bf27u, 0x5e133c24u,
        0x105ec76fu, 0xe235446cu, 0xf165b798u, 0x030e349bu, 0xd7c45070u, 0x25afd373u, 0x36ff2087u, 0xc494a384u,
        0x9a879fa0u, 0x68ec1ca3u, 0x7bbcef57u, 0x89d76c54u, 0x5d1d08bfu, 0xaf768bbcu, 0xbc267848u, 0x4e4dfb4bu,
        0x20bd8edeu, 0xd2d60dddu, 0xc186fe29u, 0x33ed7d2au, 0xe72719c1u, 0x154c9ac2u, 0x061c6936u, 0xf477ea35u,
        0xaa64d611u, 0x580f5512u, 0x4b5fa6e6u, 0xb93425e5u, 0x6dfe410eu, 0x9f95c20du, 0x8cc531f9u, 0x7eaeb2fau,
        0x30e349b1u, 0xc288cab2u, 0xd1d83946u, 0x23b3ba45u, 0xf779deaeu, 0x05125dadu, 0x1642ae59u, 0xe4292d5au,
        0xba3a117eu, 0x4851927du, 0x5b016189u, 0xa96ae28au, 0x7da08661u, 0x8fcb0562u, 0x9c9bf696u, 0x6ef07595u,
        0x417b1dbcu, 0xb3109ebfu, 0xa0406d4bu, 0x522bee48u, 0x86e18aa3u, 0x748a09a0u, 0x67dafa54u, 0x95b17957u,
        0xcba24573u, 0x39c9c670u, 0x2a993584u, 0xd8f2b687u, 0x0c38d26cu, 0xfe53516fu, 0xed03a29bu, 0x1f682198u,
        0x5125dad3u, 0xa34e59d0u, 0xb01eaa24u, 0x42752927u, 0x96bf4dccu, 0x64d4cecfu, 0x77843d3bu, 0x85efbe38u,
        0xdbfc821cu, 0x2997011fu, 0x3ac7f2ebu, 0xc8ac71e8u, 0x1c661503u, 0xee0d9600u, 0xfd5d65f4u, 0x0f36e6f7u,
        0x61c69362u, 0x93ad1061u, 0x80fde395u, 0x72966096u, 0xa65c047du, 0x5437877eu, 0x4767748au, 0xb50cf789u,
        0xeb1fcbadu, 0x197448aeu, 0x0a24bb5au, 0xf84f3859u, 0x2c855cb2u, 0xdeeedfb1u, 0xcdbe2c45u, 0x3fd5af46u,
        0x7198540du, 0x83f3d70eu, 0x90a324fau, 0x62c8a7f9u, 0xb602c312u, 0x44694011u, 0x5739b3e5u, 0xa55230e6u,
        0xfb410cc2u, 0x092a8fc1u, 0x1a7a7c35u, 0xe811ff36u, 0x3cdb9bddu, 0xceb018deu, 0xdde0eb2au, 0x2f8b6829u,
        0x82f63b78u, 0x709db87bu, 0x63cd4b8fu, 0x91a6c88cu, 0x456cac67u, 0xb7072f64u, 0xa457dc90u, 0x563c5f93u,
        0x082f63b7u, 0xfa44e0b4u, 0xe9141340u, 0x1b7f9043u, 0xcfb5f4a8u, 0x3dde77abu, 0x2e8e845fu, 0xdce5075cu,
        0x92a8fc17u, 0x60c37f14u, 0x73938ce0u, 0x81f80fe3u, 0x55326b08u, 0xa759e80bu, 0xb4091bffu, 0x466298fcu,
        0x1871a4d8u, 0xea1a27dbu, 0xf94ad42fu, 0x0b21572cu, 0xdfeb33c7u, 0x2d80b0c4u, 0x3ed04330u, 0xccbbc033u,
        0xa24bb5a6u, 0x502036a5u, 0x4370c551u, 0xb11b4652u, 0x65d122b9u, 0x97baa1bau, 0x84ea524eu, 0x7681d14du,
        0x2892ed69u, 0xdaf96e6au, 0xc9a99d9eu, 0x3bc21e9du, 0xef087a76u, 0x1d63f975u, 0x0e330a81u, 0xfc588982u,
        0xb21572c9u, 0x407ef1cau, 0x532e023eu, 0xa145813du, 0x758fe5d6u, 0x87e466d5u, 0x94b49521u, 0x66df1622u,
        0x38cc2a06u, 0xcaa7a905u, 0xd9f75af1u, 0x2b9cd9f2u, 0xff56bd19u, 0x0d3d3e1au, 0x1e6dcdeeu, 0xec064eedu,
        0xc38d26c4u, 0x31e6a5c7u, 0x22b65633u, 0xd0ddd530u, 0x0417b1dbu, 0xf67c32d8u, 0xe52cc12cu, 0x1747422fu,
        0x49547e0bu, 0xbb3ffd08u, 0xa86f0efcu, 0x5a048dffu, 0x8ecee914u, 0x7ca56a17u, 0x6ff599e3u, 0x9d9e1ae0u,
        0xd3d3e1abu, 0x21b862a8u, 0x32e8915cu, 0xc083125fu, 0x144976b4u, 0xe622f5b7u, 0xf5720643u, 0x07198540u,
        0x590ab964u, 0xab613a67u, 0xb831c993u, 0x4a5a4a90u, 0x9e902e7bu, 0x6cfbad78u, 0x7fab5e8cu, 0x8dc0dd8fu,
        0xe330a81au, 0x115b2b19u, 0x020bd8edu, 0xf0605beeu, 0x24aa3f05u, 0xd6c1bc06u, 0xc5914ff2u, 0x37faccf1u,
        0x69e9f0d5u, 0x9b8273d6u, 0x88d28022u, 0x7ab90321u, 0xae7367cau, 0x5c18e4c9u, 0x4f48173du, 0xbd23943eu,
        0xf36e6f75u, 0x0105ec76u, 0x12551f82u, 0xe03e9c81u, 0x34f4f86au, 0xc69f7b69u, 0xd5cf889du, 0x27a40b9eu,
        0x79b737bau, 0x8bdcb4b9u, 0x988c474du, 0x6ae7c44eu, 0xbe2da0a5u, 0x4c4623a6u, 0x5f16d052u, 0xad7d5351u
    };
    return (crc >> 8) ^ table[(crc ^ byte) & 255u];
}
static inline mxp_u32 mxp_crc32c(const void *bytes, mxp_u32 length)
{
    const mxp_u8 *src = (const mxp_u8 *)bytes;
    mxp_u32 i, crc = MXP_CRC32C_INITIAL;
    for (i = 0; i < length; ++i) crc = mxp_crc_byte(crc, src[i]);
    return crc ^ MXP_CRC32C_XOROUT;
}
static inline mxp_u32 mxp_record_crc(const mxp_u8 *bytes, mxp_u32 length)
{
    mxp_u32 i, crc = MXP_CRC32C_INITIAL;
    for (i = 0; i < length; ++i)
        crc = mxp_crc_byte(crc, i >= MXP_R_CRC && i < MXP_R_CRC + 4 ? 0 : bytes[i]);
    return crc ^ MXP_CRC32C_XOROUT;
}

/* No generation-invalid fault writes into a newly initialized/revoked page. */
static inline mxp_u32 mxp_metadata_fault(struct mxp *p)
{
    static const mxp_u32 expected[16] = {
        MXP_PAGE_MAGIC, MXP_ABI_VERSION, MXP_PAGE_BYTES, MXP_META_BYTES,
        MXP_RING_BYTES, MXP_HEADER_BYTES, MXP_MAX_PAYLOAD, MXP_V1_FEATURES,
        0, 0, 0, 0, MXP_H2G_BASE, MXP_G2H_BASE, MXP_GAP_BYTES, 0
    };
    mxp_u32 i, value;
    if (mxp_rd(p, MXP_M_FW_FAULT)) return MXP_FAULT_FIRMWARE;
    if (mxp_rd(p, MXP_M_PAGE_FLAGS) != MXP_PAGE_INITIALIZED)
        return MXP_FAULT_METADATA;
    mxp_order(p);
    for (i = 0; i < 16; ++i) {
        value = i >= 8 && i < 12 ? p->firmware_id.word[i - 8] : expected[i];
        if (mxp_rd(p, i * 4) != value) return MXP_FAULT_METADATA;
    }
    for (i = 0x04c; i < 0x080; i += 4)
        if (mxp_rd(p, i)) return MXP_FAULT_METADATA;
    for (i = 0x0b0; i < 0x0c0; i += 4)
        if (mxp_rd(p, i)) return MXP_FAULT_METADATA;
    for (i = 0x0f0; i < MXP_META_BYTES; i += 4)
        if (mxp_rd(p, i)) return MXP_FAULT_METADATA;
    mxp_order(p);
    if (mxp_rd(p, MXP_M_FW_FAULT)) return MXP_FAULT_FIRMWARE;
    if (mxp_rd(p, MXP_M_PAGE_FLAGS) != MXP_PAGE_INITIALIZED)
        return MXP_FAULT_METADATA;
    return 0;
}
static inline void mxp_publish_state(struct mxp *p, mxp_u32 state)
{
    mxp_drain(p);
    mxp_wr(p, mxp_own_state_off(p), state);
    mxp_drain(p);
    p->local_state = state;
}
static inline int mxp_fail(struct mxp *p, mxp_u32 reason, int publish)
{
    if (p->local_state != MXP_STATE_FAULT) {
        if (publish && p->attached && !mxp_metadata_fault(p)) {
            mxp_wr(p, p->role == MXP_HOST ? MXP_H_FAULT : MXP_G_FAULT, reason);
            mxp_publish_state(p, MXP_STATE_FAULT);
        }
        p->local_state = MXP_STATE_FAULT;
        p->diag.fault_reason = reason;
        ++p->diag.faults;
    }
    p->tx_free = p->rx_used = 0;
    p->ready = MXP_READY_ERROR | MXP_READY_HUP;
    return MXP_FAULTED;
}

/* Helpers operate only on validated cursors and word-rounded bounded lengths. */
static inline mxp_u32 mxp_ring_word(struct mxp *p, mxp_u32 base,
                                   mxp_u32 start, mxp_u32 word_offset)
{
    return mxp_rd(p, base + (start + word_offset) % MXP_RING_BYTES);
}
static inline void mxp_ring_read(struct mxp *p, mxp_u32 base, mxp_u32 start,
                                 mxp_u8 *dst, mxp_u32 bytes)
{
    mxp_u32 i;
    for (i = 0; i < bytes; i += 4)
        mxp_put_le32(dst + i, mxp_ring_word(p, base, start, i));
}
static inline void mxp_ring_write(struct mxp *p, mxp_u32 base, mxp_u32 start,
                                  const mxp_u8 *src, mxp_u32 bytes)
{
    mxp_u32 i;
    for (i = 0; i < bytes; i += 4)
        mxp_wr(p, base + (start + i) % MXP_RING_BYTES, mxp_get_le32(src + i));
}
/* Header only. Readiness does not assert payload integrity/authenticity. */
static inline int mxp_peek(struct mxp *p, mxp_u32 *length, mxp_u32 *bytes)
{
    mxp_u32 h[8], i, format;
    mxp_u32 base = p->role == MXP_HOST ? MXP_G2H_BASE : MXP_H2G_BASE;
    if (!p->rx_used) return MXP_AGAIN;
    if (p->rx_used < MXP_HEADER_BYTES)
        return mxp_fail(p, MXP_FAULT_HEADER, 1);
    for (i = 0; i < 8; ++i) h[i] = mxp_ring_word(p, base, p->rx_tail, i * 4);
    format = h[1];
    *length = format & MXP_FORMAT_LENGTH_MASK;
    if (h[0] != MXP_RECORD_MAGIC || *length < MXP_MIN_PAYLOAD ||
        *length > MXP_MAX_PAYLOAD ||
        (format >> MXP_FORMAT_TYPE_SHIFT & 255u) != MXP_TYPE_PACKET ||
        (format >> MXP_FORMAT_VERSION_SHIFT) != MXP_RECORD_VERSION)
        return mxp_fail(p, MXP_FAULT_HEADER, 1);
    *bytes = mxp_record_bytes(*length);
    if (*bytes > p->rx_used) return mxp_fail(p, MXP_FAULT_HEADER, 1);
    for (i = 0; i < 4; ++i)
        if (h[i + 4] != p->host_nonce.word[i])
            return mxp_fail(p, MXP_FAULT_IDENTITY, 1);
    if (h[2] != p->rx_sequence) return mxp_fail(p, MXP_FAULT_SEQUENCE, 1);
    return MXP_OK;
}

static inline int mxp_attach(struct mxp *p, const struct mxp_ops *ops,
                             void *cookie, enum mxp_role role,
                             const struct mxp_id *local_identity)
{
    struct mxp_id id, identity_copy, zero = {{0, 0, 0, 0}};
    struct mxp_ops ops_copy;
    mxp_u32 hs, gs, map, reason, i;
    if (!p || !ops || !ops->read32 || !ops->write32 || !ops->order ||
        !ops->drain || !local_identity || !mxp_id_nonzero(local_identity) ||
        (role != MXP_HOST && role != MXP_GUEST)) return MXP_INVALID;
    ops_copy = *ops; identity_copy = *local_identity;
    /* Caller guarantees exclusive fresh attachment. Reattach is NOT recovery. */
    for (i = 0; i < (mxp_u32)sizeof(*p); ++i) ((mxp_u8 *)p)[i] = 0;
    p->ops = ops_copy; p->cookie = cookie; p->role = role;
    p->local_id = identity_copy;
    p->firmware_id = mxp_read_id(p, MXP_M_FW_ID);
    reason = mxp_metadata_fault(p);
    if (reason || !mxp_id_nonzero(&p->firmware_id))
        return mxp_fail(p, reason ? reason : MXP_FAULT_METADATA, 0);
    hs = mxp_rd(p, MXP_H_STATE); gs = mxp_rd(p, MXP_G_STATE);
    mxp_order(p);
    map = mxp_rd(p, MXP_M_HOST_MAP);
    if (mxp_rd(p, MXP_H_TX_HEAD) || mxp_rd(p, MXP_H_RX_TAIL) ||
        mxp_rd(p, MXP_G_TX_HEAD) || mxp_rd(p, MXP_G_RX_TAIL) ||
        mxp_rd(p, MXP_H_FAULT) || mxp_rd(p, MXP_G_FAULT))
        return mxp_fail(p, MXP_FAULT_INITIAL, 0);
    id = mxp_read_id(p, MXP_G_BOOT_ID);
    if (!mxp_id_equal(&id, &zero)) return mxp_fail(p, MXP_FAULT_INITIAL, 0);
    id = mxp_read_id(p, MXP_G_HOST_ACK);
    if (!mxp_id_equal(&id, &zero)) return mxp_fail(p, MXP_FAULT_INITIAL, 0);
    id = mxp_read_id(p, MXP_H_GUEST_ACK);
    if (!mxp_id_equal(&id, &zero)) return mxp_fail(p, MXP_FAULT_INITIAL, 0);
    id = mxp_read_id(p, MXP_H_NONCE);
    mxp_order(p);
    /* Retry a raced publication before interpreting staged multiword fields. */
    if (hs != mxp_rd(p, MXP_H_STATE) || gs != mxp_rd(p, MXP_G_STATE))
        return MXP_AGAIN;
    if (gs != MXP_STATE_DOWN ||
        (role == MXP_HOST && (hs != MXP_STATE_DOWN || map || mxp_id_nonzero(&id))) ||
        (role == MXP_GUEST && (map > 1 ||
            (hs != MXP_STATE_DOWN && hs != MXP_STATE_OFFER) ||
            (hs == MXP_STATE_OFFER && (!map || !mxp_id_nonzero(&id))))))
        return mxp_fail(p, MXP_FAULT_INITIAL, 0);
    reason = mxp_metadata_fault(p);
    if (reason) return mxp_fail(p, reason, 0);
    p->attached = 1;
    p->peer_state = role == MXP_HOST ? gs : hs;
    if (role == MXP_HOST) {
        p->host_nonce = identity_copy;
        mxp_wr(p, MXP_M_HOST_MAP, MXP_HOST_MAPPING_READY); mxp_drain(p);
        mxp_write_id(p, MXP_H_NONCE, &p->host_nonce);
        mxp_publish_state(p, MXP_STATE_OFFER);
    } else if (hs == MXP_STATE_OFFER) p->host_nonce = id;
    return MXP_OK;
}

static inline int mxp_shutdown(struct mxp *p)
{
    mxp_u32 reason;
    if (!p) return MXP_INVALID;
    if (p->local_state == MXP_STATE_FAULT) return MXP_FAULTED;
    if (!p->attached) return MXP_INVALID;
    if (p->local_state == MXP_STATE_QUIESCING) return MXP_OK;
    reason = mxp_metadata_fault(p);
    if (reason) return mxp_fail(p, reason, 0);
    mxp_order(p); mxp_publish_state(p, MXP_STATE_QUIESCING);
    p->ready = MXP_READY_HUP; p->tx_free = p->rx_used = 0;
    return MXP_OK;
}

static inline int mxp_service(struct mxp *p)
{
    struct mxp_id id, ack, expected, zero = {{0, 0, 0, 0}};
    mxp_u32 reason, ps, pf, map, ph, pt, old_used, used, length, bytes;
    mxp_u32 peer_state_off, peer_id_off, peer_ack_off, own_id_off, own_ack_off;
    if (!p) return MXP_INVALID;
    if (p->local_state == MXP_STATE_FAULT) return MXP_FAULTED;
    if (!p->attached) return MXP_INVALID;
    if (p->local_state == MXP_STATE_QUIESCING) return MXP_NOT_UP;
    reason = mxp_metadata_fault(p);
    if (reason) return mxp_fail(p, reason, 0);
    if (mxp_rd(p, mxp_own_state_off(p)) != p->local_state ||
        mxp_rd(p, p->role == MXP_HOST ? MXP_H_FAULT : MXP_G_FAULT))
        return mxp_fail(p, MXP_FAULT_STATE, 1);
    map = mxp_rd(p, MXP_M_HOST_MAP);
    if (map > 1 || (p->role == MXP_HOST && map != 1))
        return mxp_fail(p, MXP_FAULT_STATE, 1);
    own_id_off = p->role == MXP_HOST ? MXP_H_NONCE : MXP_G_BOOT_ID;
    own_ack_off = p->role == MXP_HOST ? MXP_H_GUEST_ACK : MXP_G_HOST_ACK;
    expected = p->local_state == MXP_STATE_DOWN ? zero : p->local_id;
    id = mxp_read_id(p, own_id_off);
    if (!mxp_id_equal(&id, &expected)) return mxp_fail(p, MXP_FAULT_IDENTITY, 1);
    expected = p->role == MXP_HOST ?
        (p->local_state == MXP_STATE_UP ? p->guest_boot_id : zero) :
        (p->local_state == MXP_STATE_DOWN ? zero : p->host_nonce);
    ack = mxp_read_id(p, own_ack_off);
    if (!mxp_id_equal(&ack, &expected)) return mxp_fail(p, MXP_FAULT_IDENTITY, 1);
    if (mxp_rd(p, p->role == MXP_HOST ? MXP_H_TX_HEAD : MXP_G_TX_HEAD) != p->tx_head ||
        mxp_rd(p, p->role == MXP_HOST ? MXP_H_RX_TAIL : MXP_G_RX_TAIL) != p->rx_tail)
        return mxp_fail(p, MXP_FAULT_OFFSET, 1);
    peer_state_off = p->role == MXP_HOST ? MXP_G_STATE : MXP_H_STATE;
    peer_id_off = p->role == MXP_HOST ? MXP_G_BOOT_ID : MXP_H_NONCE;
    peer_ack_off = p->role == MXP_HOST ? MXP_G_HOST_ACK : MXP_H_GUEST_ACK;
    ps = mxp_rd(p, peer_state_off); mxp_order(p);
    id = mxp_read_id(p, peer_id_off); ack = mxp_read_id(p, peer_ack_off);
    pf = mxp_rd(p, p->role == MXP_HOST ? MXP_G_FAULT : MXP_H_FAULT);
    mxp_order(p);
    if (ps != mxp_rd(p, peer_state_off)) { p->ready = 0; return MXP_AGAIN; }
    ph = mxp_rd(p, p->role == MXP_HOST ? MXP_G_TX_HEAD : MXP_H_TX_HEAD);
    mxp_order(p);
    pt = mxp_rd(p, p->role == MXP_HOST ? MXP_G_RX_TAIL : MXP_H_RX_TAIL);
    /* A peer can advance ACCEPT->UP and enqueue between the identity snapshot
     * and cursor reads. Expand the snapshot before interpreting any cursors. */
    mxp_order(p);
    if (ps != mxp_rd(p, peer_state_off)) { p->ready = 0; return MXP_AGAIN; }
    if (ps > MXP_STATE_FAULT || ps < p->peer_state ||
        (p->role == MXP_HOST && ps == MXP_STATE_OFFER) ||
        (p->role == MXP_GUEST && ps == MXP_STATE_ACCEPT))
        return mxp_fail(p, MXP_FAULT_STATE, 1);
    p->peer_state = ps;
    if (ps == MXP_STATE_FAULT || pf) return mxp_fail(p, MXP_FAULT_PEER, 1);
    if (ps == MXP_STATE_QUIESCING) {
        int stopped = mxp_shutdown(p);
        return stopped == MXP_FAULTED ? stopped : MXP_NOT_UP;
    }
    /* HOST_MAP was possibly sampled before the host published OFFER. */
    if (p->role == MXP_GUEST) map = mxp_rd(p, MXP_M_HOST_MAP);
    if (p->role == MXP_HOST) {
        if ((p->local_state == MXP_STATE_UP && ps == MXP_STATE_DOWN) ||
            (p->local_state == MXP_STATE_OFFER && ps == MXP_STATE_UP))
            return mxp_fail(p, MXP_FAULT_STATE, 1);
        if (ps == MXP_STATE_ACCEPT || ps == MXP_STATE_UP) {
            if (!mxp_id_nonzero(&id) || !mxp_id_equal(&ack, &p->host_nonce) ||
                (mxp_id_nonzero(&p->guest_boot_id) && !mxp_id_equal(&id, &p->guest_boot_id)))
                return mxp_fail(p, MXP_FAULT_IDENTITY, 1);
            p->guest_boot_id = id;
        }
    } else {
        if ((p->local_state != MXP_STATE_DOWN && ps == MXP_STATE_DOWN) ||
            (p->local_state == MXP_STATE_DOWN && ps == MXP_STATE_UP))
            return mxp_fail(p, MXP_FAULT_STATE, 1);
        if (ps == MXP_STATE_OFFER || ps == MXP_STATE_UP) {
            if (map != 1 || !mxp_id_nonzero(&id) ||
                (mxp_id_nonzero(&p->host_nonce) && !mxp_id_equal(&id, &p->host_nonce)) ||
                (ps == MXP_STATE_UP && !mxp_id_equal(&ack, &p->local_id)))
                return mxp_fail(p, MXP_FAULT_IDENTITY, 1);
            p->host_nonce = id;
        }
    }
    if (!mxp_offset_valid(ph) || !mxp_offset_valid(pt) ||
        (ps != MXP_STATE_UP && (ph || pt)))
        return mxp_fail(p, MXP_FAULT_OFFSET, 1);
    /* Credit/head cannot move further than the other side was entitled to. */
    old_used = mxp_distance(p->peer_head, p->rx_tail);
    if (old_used > MXP_MAX_USED ||
        mxp_distance(ph, p->peer_head) > MXP_MAX_USED - old_used ||
        mxp_distance(pt, p->peer_tail) > mxp_distance(p->tx_head, p->peer_tail))
        return mxp_fail(p, MXP_FAULT_OFFSET, 1);
    used = mxp_distance(p->tx_head, pt);
    p->rx_used = mxp_distance(ph, p->rx_tail);
    if (used > MXP_MAX_USED || p->rx_used > MXP_MAX_USED)
        return mxp_fail(p, MXP_FAULT_OFFSET, 1);
    p->peer_head = ph; p->peer_tail = pt; p->tx_free = MXP_MAX_USED - used;
    reason = mxp_metadata_fault(p);
    if (reason) return mxp_fail(p, reason, 0);
    if (p->role == MXP_HOST && p->local_state == MXP_STATE_OFFER && ps == MXP_STATE_ACCEPT) {
        mxp_write_id(p, MXP_H_GUEST_ACK, &p->guest_boot_id);
        mxp_publish_state(p, MXP_STATE_UP);
    } else if (p->role == MXP_GUEST && p->local_state == MXP_STATE_DOWN && ps == MXP_STATE_OFFER) {
        p->guest_boot_id = p->local_id;
        mxp_write_id(p, MXP_G_BOOT_ID, &p->guest_boot_id);
        mxp_write_id(p, MXP_G_HOST_ACK, &p->host_nonce);
        mxp_publish_state(p, MXP_STATE_ACCEPT);
    } else if (p->role == MXP_GUEST && p->local_state == MXP_STATE_ACCEPT && ps == MXP_STATE_UP) {
        mxp_publish_state(p, MXP_STATE_UP);
    }
    p->ready = 0;
    if (p->local_state != MXP_STATE_UP || ps != MXP_STATE_UP) return MXP_NOT_UP;
    if (p->rx_used) {
        if (mxp_peek(p, &length, &bytes) != MXP_OK) return MXP_FAULTED;
        p->ready |= MXP_READY_READ;
    }
    if (p->tx_free >= mxp_record_bytes(MXP_MIN_PAYLOAD)) p->ready |= MXP_READY_WRITE;
    return MXP_OK;
}

static inline int mxp_send(struct mxp *p, const void *payload, mxp_u32 length)
{
    const mxp_u8 *src = (const mxp_u8 *)payload;
    mxp_u32 i, bytes, base, head;
    int result;
    if (!p || !payload || length < MXP_MIN_PAYLOAD || length > MXP_MAX_PAYLOAD)
        return MXP_INVALID;
    result = mxp_service(p); if (result != MXP_OK) return result;
    bytes = mxp_record_bytes(length);
    if (p->tx_free < bytes) { ++p->diag.tx_full; return MXP_AGAIN; }
    for (i = 0; i < bytes; ++i) p->scratch[i] = 0;
    mxp_put_le32(p->scratch + MXP_R_MAGIC, MXP_RECORD_MAGIC);
    mxp_put_le32(p->scratch + MXP_R_FORMAT, length |
        (MXP_TYPE_PACKET << MXP_FORMAT_TYPE_SHIFT) |
        (MXP_RECORD_VERSION << MXP_FORMAT_VERSION_SHIFT));
    mxp_put_le32(p->scratch + MXP_R_SEQUENCE, p->tx_sequence);
    for (i = 0; i < 4; ++i)
        mxp_put_le32(p->scratch + MXP_R_SESSION + i * 4, p->host_nonce.word[i]);
    for (i = 0; i < length; ++i) p->scratch[MXP_HEADER_BYTES + i] = src[i];
    mxp_put_le32(p->scratch + MXP_R_CRC, mxp_record_crc(p->scratch, bytes));
    base = p->role == MXP_HOST ? MXP_H2G_BASE : MXP_G2H_BASE;
    mxp_ring_write(p, base, p->tx_head, p->scratch, bytes);
    mxp_drain(p);
    /* A peer/generation failure here leaves unpublished free-space data only. */
    result = mxp_service(p); if (result != MXP_OK) return result;
    head = (p->tx_head + bytes) % MXP_RING_BYTES;
    mxp_wr(p, p->role == MXP_HOST ? MXP_H_TX_HEAD : MXP_G_TX_HEAD, head);
    mxp_drain(p); p->tx_head = head; p->tx_free -= bytes;
    ++p->tx_sequence; ++p->diag.tx_packets; p->diag.tx_bytes += length;
    if (p->tx_free < mxp_record_bytes(MXP_MIN_PAYLOAD)) p->ready &= ~MXP_READY_WRITE;
    return MXP_OK;
}
static inline int mxp_recv(struct mxp *p, void *payload, mxp_u32 capacity,
                           mxp_u32 *length)
{
    mxp_u8 *dst = (mxp_u8 *)payload;
    mxp_u32 len, bytes, i, base, tail;
    int result;
    if (!p || !length || (!payload && capacity)) return MXP_INVALID;
    *length = 0;
    result = mxp_service(p); if (result != MXP_OK) return result;
    result = mxp_peek(p, &len, &bytes);
    if (result == MXP_AGAIN) { ++p->diag.rx_empty; return result; }
    if (result != MXP_OK) return result;
    if (capacity < len) { *length = len; ++p->diag.rx_short; return MXP_SHORT; }
    base = p->role == MXP_HOST ? MXP_G2H_BASE : MXP_H2G_BASE;
    mxp_ring_read(p, base, p->rx_tail, p->scratch, bytes);
    if (mxp_get_le32(p->scratch + MXP_R_MAGIC) != MXP_RECORD_MAGIC ||
        mxp_get_le32(p->scratch + MXP_R_FORMAT) != (len |
            (MXP_TYPE_PACKET << MXP_FORMAT_TYPE_SHIFT) |
            (MXP_RECORD_VERSION << MXP_FORMAT_VERSION_SHIFT)))
        return mxp_fail(p, MXP_FAULT_HEADER, 1);
    if (mxp_get_le32(p->scratch + MXP_R_SEQUENCE) != p->rx_sequence)
        return mxp_fail(p, MXP_FAULT_SEQUENCE, 1);
    for (i = 0; i < 4; ++i)
        if (mxp_get_le32(p->scratch + MXP_R_SESSION + i * 4) != p->host_nonce.word[i])
            return mxp_fail(p, MXP_FAULT_IDENTITY, 1);
    if (mxp_get_le32(p->scratch + MXP_R_CRC) != mxp_record_crc(p->scratch, bytes))
        return mxp_fail(p, MXP_FAULT_CRC, 1);
    for (i = MXP_HEADER_BYTES + len; i < bytes; ++i)
        if (p->scratch[i]) return mxp_fail(p, MXP_FAULT_HEADER, 1);
    result = mxp_service(p); if (result != MXP_OK) return result;
    for (i = 0; i < len; ++i) dst[i] = p->scratch[MXP_HEADER_BYTES + i];
    mxp_order(p);
    tail = (p->rx_tail + bytes) % MXP_RING_BYTES;
    mxp_wr(p, p->role == MXP_HOST ? MXP_H_RX_TAIL : MXP_G_RX_TAIL, tail);
    mxp_drain(p); p->rx_tail = tail; p->rx_used -= bytes;
    ++p->rx_sequence; ++p->diag.rx_packets; p->diag.rx_bytes += len;
    *length = len;
    if (!p->rx_used) p->ready &= ~MXP_READY_READ;
    return MXP_OK;
}
static inline mxp_u32 mxp_readiness(struct mxp *p, mxp_u32 next_tx_length)
{
    int result = mxp_service(p);
    if (!p) return MXP_READY_ERROR | MXP_READY_HUP;
    if (result != MXP_OK) return p->ready;
    p->ready &= ~MXP_READY_WRITE;
    if (next_tx_length >= MXP_MIN_PAYLOAD && next_tx_length <= MXP_MAX_PAYLOAD &&
        p->tx_free >= mxp_record_bytes(next_tx_length)) p->ready |= MXP_READY_WRITE;
    return p->ready;
}
static inline void mxp_get_status(const struct mxp *p, struct mxp_status *out)
{
    if (!p || !out) return;
    out->local_state = p->local_state; out->peer_state = p->peer_state;
    out->fault_reason = p->diag.fault_reason; out->ready = p->ready;
    out->tx_free = p->tx_free; out->rx_used = p->rx_used;
    out->tx_sequence = p->tx_sequence; out->rx_sequence = p->rx_sequence;
    out->firmware_id = p->firmware_id; out->host_nonce = p->host_nonce;
    out->guest_boot_id = p->guest_boot_id;
}
static inline void mxp_get_diag(const struct mxp *p, struct mxp_diag *out)
{ if (p && out) *out = p->diag; }
#endif
