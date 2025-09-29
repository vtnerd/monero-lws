  // Copyright (c) 2018-2020, The Monero Project
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without modification, are
// permitted provided that the following conditions are met:
//
// 1. Redistributions of source code must retain the above copyright notice, this list of
//    conditions and the following disclaimer.
//
// 2. Redistributions in binary form must reproduce the above copyright notice, this list
//    of conditions and the following disclaimer in the documentation and/or other
//    materials provided with the distribution.
//
// 3. Neither the name of the copyright holder nor the names of its contributors may be
//    used to endorse or promote products derived from this software without specific
//    prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY
// EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL
// THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
// PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT,
// STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF
// THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
#pragma once

#include <array>
#include <boost/multiprecision/cpp_int.hpp>
#include <boost/uuid/uuid.hpp>
#include <cassert>
#include <cstdint>
#include <iosfwd>
#include <limits>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "db/fwd.h"
#include "carrot_core/core_types.h"
#include "crypto/crypto.h"
#include "lmdb/util.h"
#include "ringct/rctTypes.h" //! \TODO brings in lots of includes, try to remove
#include "wire/fwd.h"
#include "wire/json/fwd.h"
#include "wire/msgpack/fwd.h"
#include "wire/traits.h"
#include "wire/wrapper/array.h"

namespace carrot { class key_image_device; }

namespace lws
{
namespace db
{
  /*
    Enum classes are used because they generate identical code to native integer
    types, but are not implicitly convertible to each other or any integer types.
    They also have comparison but not arithmetic operators defined.
  */

  //! References an account stored in the database, faster than by address
  enum class account_id : std::uint32_t
  {
    invalid = std::uint32_t(-1) //!< Always represents _not an_ account id.
  };
  WIRE_AS_INTEGER(account_id);

  //! Number of seconds since UNIX epoch.
  enum class account_time : std::uint32_t {};
  WIRE_AS_INTEGER(account_time);

  //! References a block height
  enum class block_id : std::uint64_t
  {
    txpool = std::uint64_t(-1) //! Represents not-yet-a-block
  };
  WIRE_AS_INTEGER(block_id);

  inline constexpr std::uint64_t to_uint(const block_id src) noexcept
  { return std::uint64_t(src); }

  inline constexpr block_id add(const block_id src, const std::uint64_t value) noexcept
  { return block_id(std::uint64_t(src) + value); }

  inline constexpr block_id increment(const block_id src) noexcept
  { return add(src, 1); }

  //! References a global output number, as determined by the public chain
  struct output_id
  {
    //! \return Special ID for outputs not yet in a block.
    static constexpr output_id txpool() noexcept
    { return {0, std::numeric_limits<std::uint64_t>::max()}; }

    //! \return Special ID for unknown spent output
    static constexpr output_id unknown_spend() noexcept
    { return {0, std::numeric_limits<std::uint64_t>::max() - 1}; }

    // New output ids, post fcmp++/carrot are called `global`

    static constexpr output_id unified(const std::uint64_t id) noexcept
    { return {std::numeric_limits<std::uint64_t>::max(), id}; }

    constexpr bool is_unified() const noexcept
    { return high == std::numeric_limits<std::uint64_t>::max(); }

    std::uint64_t high; //!< Amount on public chain; rct outputs are `0`
    std::uint64_t low;  //!< Offset within `amount` on the public chain
  };
  WIRE_DECLARE_OBJECT(output_id);

  enum class account_status : std::uint8_t
  {
    active = 0, //!< Actively being scanned and reported by API
    inactive,   //!< Not being scanned, but still reported by API
    hidden      //!< Not being scanned or reported by API
  };
  WIRE_DECLARE_ENUM(account_status);

  enum account_flags : std::uint8_t
  {
    default_account = 0,
    admin_account   = 1,          //!< Indicates `key` can be used for admin requests
    account_generated_locally = 2,//!< Flag sent by client on initial login request
    view_balance_key = 4,         //!< Indicates `key` is carrot v1 view-balance
  };

  enum class request : std::uint8_t
  {
    create = 0, //!< Add a new account
    import_scan //!< Set account start and scan height to zero.
  };
  WIRE_DECLARE_ENUM(request);

  /*!
    DB does not use `crypto::secret_key` because it is not POD (UB to copy over
    entire struct). LMDB is keeping a copy in process memory anyway (row
    encryption not currently used). The roadmap recommends process isolation
    per-connection by default as a defense against viewkey leaks due to bug. */

  struct view_key : crypto::ec_scalar {};
  // wire::is_blob trait below

  //! Format stored in the DB in account and creation request
  struct account_pubs
  {
    crypto::public_key view_public;//!< In address format; see `carrot::account`. Must be first.
    crypto::public_key flex_public;//!< Partial spend pubkey when carrot view-balance, otherwise full spend-public
  };
  static_assert(sizeof(account_pubs) == 64, "padding in account pubs");
  WIRE_DECLARE_OBJECT(account_pubs);


  //! The public keys of a monero address (as encoded in base58)
  struct account_address
  {
    explicit account_address(const account& acct);
    explicit account_address(const request_info& info);
    explicit account_address(const account_pubs& pubs, const carrot::balance_secrets* secrets);
    explicit account_address(const account_pubs& pubs, const crypto::secret_key* kgi);

    //! This constructor assumes `pubs` is NOT for a balance key 
    explicit account_address(const account_pubs& pubs)
      : account_address(pubs, static_cast<crypto::secret_key*>(nullptr))
    {}

    explicit account_address(const account_pubs& pubs, const std::unique_ptr<const carrot::balance_secrets> secrets)
      : account_address(pubs, secrets.get())
    {}

    account_address(const crypto::public_key& view, const crypto::public_key& spend) noexcept
      : view_public(view), spend_public(spend)
    {}

    account_address() noexcept
      : account_address(crypto::public_key{}, crypto::public_key{})
    {}

    account_address(const account_address&) = default;
    account_address& operator=(const account_address&) = default;

    crypto::public_key view_public; //!< Must be first for LMDB optimizations.
    crypto::public_key spend_public;
  };
  static_assert(sizeof(account_address) == 64, "padding in account_address");
  WIRE_DECLARE_OBJECT(account_address);
  
  //! Major index of a subaddress
  enum class major_index : std::uint32_t { primary = 0 };
  WIRE_AS_INTEGER(major_index);

  inline constexpr std::uint32_t to_uint(const major_index src) noexcept
  { return std::uint32_t(src); }

  //! Minor index of a subaddress
  enum class minor_index : std::uint32_t { primary = 0 };
  WIRE_AS_INTEGER(minor_index);

  inline constexpr std::uint32_t to_uint(const minor_index src) noexcept
  { return std::uint32_t(src); }

  //! Range within a major index
  using index_range = std::array<minor_index, 2>;

  //! Ranges within a major index
  using min_index_ranges = wire::min_element_size<2>;
  using index_ranges = wire::array_<std::vector<index_range>, min_index_ranges>;

  //! Compatible with msgpack_table
  using subaddress_dict = std::pair<major_index, index_ranges>;
  bool check_subaddress_dict(const subaddress_dict&);
  WIRE_DECLARE_OBJECT(subaddress_dict);

  //! A specific (sub)address index
  struct address_index
  {
    major_index maj_i;
    minor_index min_i;

    crypto::public_key get_spend_public(account_address const& base, crypto::secret_key const& view) const;
    crypto::public_key get_spend_public(carrot::account const& base, crypto::secret_key const& address) const;
    constexpr bool is_zero() const noexcept
    {
      return maj_i == major_index::primary && min_i == minor_index::primary;
    }
    static constexpr address_index primary() noexcept
    {
      return {major_index::primary, minor_index::primary};
    }
  };
  static_assert(sizeof(address_index) == 4 * 2, "padding in address_index");
  WIRE_DECLARE_OBJECT(address_index);

  //! Maps a subaddress pubkey to its index values
  struct subaddress_map
  {
    crypto::public_key subaddress; //!< Must be first for LMDB optimzations
    address_index index;
  };
  static_assert(sizeof(subaddress_map) == 32 + 4 * 2, "padding in subaddress_map");
  WIRE_DECLARE_OBJECT(subaddress_map);

  struct account
  {
    account_id id;          //!< Must be first for LMDB optimizations
    account_time access;    //!< Last time `get_address_info` was called.
    account_pubs pubs;
    view_key key;           //!< Doubles as authorization handle for REST API.
    block_id scan_height;   //!< Last block scanned; check-ins are always by block
    block_id start_height;  //!< Account started scanning at this block height
    account_time creation;  //!< Time account first appeared in database.
    account_flags flags;    //!< Additional account info bitmask.
    char reserved[3];
    address_index lookahead;
    block_id lookahead_fail;

    std::unique_ptr<carrot::balance_secrets> get_balance_secrets() const;
  };
  static_assert(sizeof(account) == (4 * 2) + 64 + 32 + (8 * 2) + (4 * 2) + (4 * 2) + 8, "padding in account");
  void write_bytes(wire::writer&, const account&, bool show_key = false);

  //! Used with quick and full sync mode
  struct block_info
  {
    block_id id;      //!< Must be first for LMDB optimizations
    crypto::hash hash;
  };
  static_assert(sizeof(block_info) == 8 + 32, "padding in block_info");
  WIRE_DECLARE_OBJECT(block_info);

  struct block_difficulty
  {
    using unsigned_int = boost::multiprecision::uint128_t;

    std::uint64_t high;
    std::uint64_t low;

    void set_difficulty(const unsigned_int& in);
    unsigned_int get_difficulty() const;
  };
  static_assert(sizeof(block_difficulty) == 8 * 2, "padding in block_difficulty");
  WIRE_DECLARE_OBJECT(block_difficulty);

  //! Used with untrusted daemons / full sync mode
  struct block_pow
  {
    block_id id;
    std::uint64_t timestamp;
    block_difficulty cumulative_diff; 
  };
  static_assert(sizeof(block_pow) == 8 * 4, "padding in blow_pow");
  WIRE_DECLARE_OBJECT(block_pow);

  //! Used during sync "check-ins" if --untrusted-daemon
  struct pow_sync
  {
    std::uint64_t timestamp;
    block_difficulty cumulative_diff;
  };

  //! `output`s and `spend`s are sorted by these fields to make merging easier.
  struct transaction_link
  {
    block_id height;      //!< Block height containing transaction
    crypto::hash tx_hash; //!< Hash of the transaction
  };

  //! Additional flags stored in `output`s.
  enum extra : std::uint8_t
  {
    coinbase_output = 1,
    ringct_output   = 2,
    change_output   = 4
  };

  //! Packed information stored in `output`s.
  enum class extra_and_length : std::uint8_t {};

  //! \return `val` and `length` packed into a single byte.
  inline extra_and_length pack(extra val, std::uint8_t length) noexcept
  {
    assert(length == 0 || length == 8 || length == 32);
    return extra_and_length((std::uint8_t(val) << 6) | (length & 0x28) | ((std::uint8_t(val) & 0x1c) >> 2));
  }

  //! \return `extra` and length unpacked from a single byte.
  inline std::pair<extra, std::uint8_t> unpack(extra_and_length val) noexcept
  {
    const std::uint8_t real_val = std::uint8_t(val);
    return {extra(real_val >> 6 | ((real_val & 0x7) << 2)), std::uint8_t(real_val & 0x28)};
  }

  // `output.spend_meta.mixin` is set to one of two below values when carrot
  constexpr const std::uint32_t carrot_external = std::numeric_limits<std::uint32_t>::max();
  constexpr const std::uint32_t carrot_internal = carrot_external - 1;

  //! Information for an output that has been received by an `account`.
  struct output
  {
    transaction_link link;        //! Orders and links `output` to `spend`s.

    //! Data that a linked `spend` needs in some REST endpoints.
    struct spend_meta_
    {
      output_id id;             //!< Unique id for output within monero
      // `link` and `id` must be in this order for LMDB optimizations
      std::uint64_t amount;
      std::uint32_t mixin_count;//!< Ring-size of TX or `carrot_output`
      std::uint32_t index;      //!< Offset within a tx
      crypto::public_key tx_public;

      constexpr bool is_carrot() const noexcept
      { return carrot_internal <= mixin_count; }

      //! \return `mixin` value as used by LWS-RPC.
      constexpr std::uint32_t rpc_mixin() const noexcept
      { return is_carrot() ? std::numeric_limits<std::uint32_t>::max() : mixin_count; }

      //! \return metadata when an external receive triggered an unknown spend
      static constexpr spend_meta_ unknown() noexcept
      {
        return spend_meta_{
          .id = output_id::unknown_spend(),
          .mixin_count = carrot_external
        }; 
      }
    } spend_meta;

    std::uint64_t timestamp;
    std::uint64_t unlock_time; //!< Not always a timestamp; mirrors chain value.
    crypto::hash tx_prefix_hash;
    crypto::public_key pub;    //!< One-time spendable public key.
    union binding_
    {
      rct::key ringct_blind; //!< If ringct and NOT carrot, contains ringct blind
      crypto::key_image first_image; //!< First in tx if carrot
    } binding;
    char reserved[7];
    extra_and_length extra;    //!< Extra info + length of payment id
    union payment_id_
    {
      crypto::hash8 short_;  //!< Decrypted short payment id
      crypto::hash long_;    //!< Long version of payment id (always decrypted)
    } payment_id;
    std::uint64_t fee;       //!< Total fee for transaction
    address_index recipient;
    ::carrot::encrypted_janus_anchor_t anchor;

    constexpr bool is_carrot() const noexcept { return spend_meta.is_carrot(); }
  };
  static_assert(
    sizeof(output) == 8 + 32 + (8 * 3) + (4 * 2) + 32 + (8 * 2) + (32 * 3) + 7 + 1 + 32 + 8 + 2 * 4 + 16,
    "padding in output"
  );
  WIRE_DECLARE_OBJECT(output);

  //! Information about a possible spend of a received `output`.
  struct spend
  {
    transaction_link link;    //!< Orders and links `spend` to `output`.
    crypto::key_image image;  //!< Unique ID for the spend
    output_id source;         //!< The output being spent
    // `link`, `image`, and `source` must in this order for LMDB optimizations
    std::uint64_t timestamp;  //!< Timestamp of spend
    std::uint64_t unlock_time;//!< Unlock time of spend
    std::uint32_t mixin_count;//!< Ring-size of TX output or carrot_output
    char reserved[3];
    std::uint8_t length;      //!< Length of `payment_id` field (0..32).
    crypto::hash payment_id;  //!< Unencrypted only, can't decrypt spend
    address_index sender;
  };
  static_assert(sizeof(spend) == 8 + 32 * 2 + 8 * 4 + 4 + 3 + 1 + 32 + 2 * 4, "padding in spend");
  WIRE_DECLARE_OBJECT(spend);

  //! Key image and info needed to retrieve primary `spend` data.
  struct key_image
  {
    crypto::key_image value; //!< Actual key image value
    // The above field needs to be first for LMDB optimizations
    transaction_link link;   //!< Link to `spend` and `output`.
  };
  WIRE_DECLARE_OBJECT(key_image);

  struct request_info
  {
    account_pubs pubs;//!< Must be first for LMDB optimizations
    view_key key;
    block_id start_height;
    account_time creation;        //!< Time the request was created.
    account_flags creation_flags; //!< Generated locally?
    char reserved[3];
    address_index lookahead;      //!< Desired subaddress lookahead

    std::unique_ptr<carrot::balance_secrets> get_balance_secrets() const;
  };
  static_assert(sizeof(request_info) == 64 + 32 + 8 + (4 * 2) + (4*2), "padding in request_info");
  void write_bytes(wire::writer& dest, const request_info& self, bool show_key = false);

  enum class webhook_type : std::uint8_t
  {
    tx_confirmation = 0, // cannot change values - stored in DB
    new_account,
    tx_spend
    // unconfirmed_tx,
    // new_block
    // confirmed_tx,
    // double_spend_tx,
    // tx_confidence
  };
  WIRE_DECLARE_ENUM(webhook_type);

  //! Key for upcoming webhooks or in-progress webhooks
  struct webhook_key
  {
    account_id user;
    webhook_type type;
    char reserved[3];
  };
  static_assert(sizeof(webhook_key) == 4 + 1 + 3, "padding in webhook_key");
  WIRE_DECLARE_OBJECT(webhook_key);

  //! Webhook values used to sort by duplicate keys
  struct webhook_dupsort
  {
    std::uint64_t payment_id; //!< Only used with `tx_confirmation` type.
    boost::uuids::uuid event_id;
  };
  static_assert(sizeof(webhook_dupsort) == 8 + 16, "padding in webhoook");

  //! Variable length data for a webhook key/event
  struct webhook_data
  {
    std::string url;
    std::string token;
    std::uint32_t confirmations;
  };
  WIRE_MSGPACK_DECLARE_OBJECT(webhook_data);

  //! Compatible with lmdb::table code
  using webhook_value = std::pair<webhook_dupsort, webhook_data>;
  WIRE_DECLARE_OBJECT(webhook_value);

  //! Returned by DB when a webhook event "tripped"
  struct webhook_tx_confirmation
  {
    webhook_key key;
    webhook_value value;
    output tx_info;
  };
  WIRE_DECLARE_OBJECT(webhook_tx_confirmation);

  //! Returned by DB when a webhook event "tripped"
  struct webhook_tx_spend
  {
    webhook_key key;
    webhook_value value;
    struct tx_info_
    {
      spend input;
      output::spend_meta_ source;
    } tx_info;
  };
  void write_bytes(wire::writer&, const webhook_tx_spend&);

  //! References a specific output that triggered a webhook
  struct webhook_output
  {
    transaction_link tx;
    output_id out;
  };

  //! References all info from a webhook that triggered
  struct webhook_event
  {
    webhook_output link;
    webhook_dupsort link_webhook;
  };
  void write_bytes(wire::json_writer&, const webhook_event&);

  //! Returned by DB when a webhook event "tripped"
  struct webhook_new_account
  {
    webhook_value value;
    account_address account;
  };
  void write_bytes(wire::writer&, const webhook_new_account&);

  std::size_t get_hash(account_address const& value) noexcept;
  bool operator==(account_address const& left, account_address const& right) noexcept;
  inline bool operator!=(account_address const& left, account_address const& right) noexcept
  {
    return !(left == right);
  }

  inline constexpr bool operator==(address_index const& left, address_index const& right) noexcept
  {
    return left.maj_i == right.maj_i && left.min_i == right.min_i;
  }
  inline constexpr bool operator!=(address_index const& left, address_index const& right) noexcept
  {
    return left.maj_i != right.maj_i || left.min_i != right.min_i;
  }

  inline constexpr bool operator<(address_index const& left, address_index const& right) noexcept
  {
    return left.maj_i == right.maj_i ?
      left.min_i < right.min_i : left.maj_i < right.maj_i;
  }


  bool operator==(transaction_link const& left, transaction_link const& right) noexcept;
  bool operator<(transaction_link const& left, transaction_link const& right) noexcept;
  bool operator<=(transaction_link const& left, transaction_link const& right) noexcept;

  inline constexpr bool operator==(output_id left, output_id right) noexcept
  {
    return left.high == right.high && left.low == right.low;
  }
  inline constexpr bool operator!=(output_id left, output_id right) noexcept
  {
    return left.high != right.high || left.low != right.low;
  }
  inline constexpr bool operator<(output_id left, output_id right) noexcept
  {
    return left.high == right.high ?
      left.low < right.low : left.high < right.high;
  }
  inline constexpr bool operator<=(output_id left, output_id right) noexcept
  {
    return left.high == right.high ?
      left.low <= right.low : left.high < right.high;
  }
  inline constexpr bool operator<(const webhook_key& left, const webhook_key& right) noexcept
  {
    return left.user == right.user ?
      left.type < right.type : left.user < right.user;
  }

  bool operator<(const webhook_dupsort& left, const webhook_dupsort& right) noexcept;

  inline bool operator==(const webhook_output& left, const webhook_output& right) noexcept
  {
    return left.out == right.out && left.tx == right.tx;
  }
  inline bool operator<(const webhook_output& left, const webhook_output& right) noexcept
  {
    return left.tx == right.tx ? left.out < right.out : left.tx < right.tx;
  }
  inline bool operator<(const webhook_event& left, const webhook_event& right) noexcept
  {
    return left.link == right.link ?
      left.link_webhook < right.link_webhook : left.link < right.link;
  }


  /*!
    Write `address` to `out` in base58 format using `lws::config::network` to
    determine tag. */
  std::ostream& operator<<(std::ostream& out, account_address const& address);
} // db
} // lws

namespace wire
{
  template<>
   struct is_blob<lws::db::view_key>
    : std::true_type
  {};
}

namespace std
{
  template<>
  struct hash<lws::db::account_address>
  {
    std::size_t operator()(lws::db::account_address const& value) const noexcept
    { return lws::db::get_hash(value); }
  };
}
