// Copyright (c) 2025, The Monero Project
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

#include "carrot.h"

#include "carrot_core/account_secrets.h"     // monero/src
#include "carrot_core/address_utils.h"       // monero/src
#include "carrot_core/carrot_enote_types.h"  // monero/src
#include "carrot_core/device.h"              // monero/src
#include "carrot_core/device_ram_borrowed.h" // monero/src
#include "carrot_core/enote_utils.h"         // monero/src
#include "carrot_impl/address_device_ram_borrowed.h" // monero/src
#include "carrot_impl/format_utils.h"     // monero/src
#include "carrot_impl/key_image_device_composed.h"   // monero/src:w
#include "db/data.h"
#include "ringct/rctOps.h"               // monero/src
#include "wire.h"
#include "wire/adapted/crypto.h"

namespace lws { namespace carrot
{
  balance_secrets::balance_secrets(const db::account_pubs& pubs, const crypto::secret_key& svb)
  {
    crypto::secret_key preimage{};
    ::carrot::make_carrot_generateimage_preimage(svb, preimage);
    ::carrot::make_carrot_generateimage_key(preimage, pubs.flex_public, kgi);
    ::carrot::make_carrot_generateaddress_secret(svb, sga);
    ::carrot::make_carrot_viewincoming_key(svb, kv);
  }

  namespace
  {
    template<typename F, typename T>
    void map_balance_secrets(F& format, T& self)
    {
      wire::object(format, WIRE_FIELD_ID(0, kgi), WIRE_FIELD_ID(1, kv), WIRE_FIELD_ID(2, sga));
    }

    crypto::public_key get_account_view_public(const crypto::public_key& spend_public, const crypto::secret_key& kv)
    {
      return rct2pk(scalarmultKey(rct::pk2rct(spend_public), rct::sk2rct(kv)));
    }
  }
  WIRE_DEFINE_OBJECT(balance_secrets, map_balance_secrets);

  account::account(const db::account& source)
    : account(source, source.get_balance_secrets())
  {}

  account::account(const db::account& source, balance_secrets const* const secrets) 
    : view_public{}, spend_public{source.pubs.flex_public}
  {
    crypto::secret_key kv;
    if (secrets)
    {
      kv = secrets->kv;
      spend_public = db::account_address{source.pubs, secrets}.spend_public;
    }
    else
      unwrap(unwrap(kv)) = source.key;

    view_public = get_account_view_public(spend_public, kv);
  }

  std::optional<full_context> full_context::generate(const db::output& source, const db::account_address& primary, const crypto::secret_key& flex_key, balance_secrets const* const secrets)
  {
    if (!source.is_carrot())
      return std::nullopt;

    mx25519_pubkey shared{};
    const auto flags = db::unpack(source.extra).first;
    const bool is_coinbase = flags & db::coinbase_output; 
    const mx25519_pubkey de = ::carrot::raw_byte_convert<mx25519_pubkey>(source.spend_meta.tx_public);
    const ::carrot::input_context_t context =
      is_coinbase ?
        ::carrot::make_carrot_input_context_coinbase(std::uint64_t(source.link.height)) :
        ::carrot::make_carrot_input_context(source.binding.first_image);

    if (source.spend_meta.mixin_count == db::carrot_external)
    {
      const crypto::secret_key& incoming =
        secrets ? secrets->kv : flex_key;

      if (!::carrot::try_make_carrot_shared_key_receiver(incoming, de, shared))
        return std::nullopt;
    }
    else
      shared = ::carrot::raw_byte_convert<mx25519_pubkey>(unwrap(unwrap(flex_key)));

    full_context out{};
    ::carrot::make_carrot_view_tag(shared.data, context, source.pub, out.binding.view_tag);

    if (!is_coinbase)
    {
      const ::carrot::CarrotEnoteType type =
        flags & db::change_output ?
          ::carrot::CarrotEnoteType::CHANGE : ::carrot::CarrotEnoteType::PAYMENT;

      carrot::account account{};
      if (secrets)
      {
        account.view_public = get_account_view_public(primary.spend_public, secrets->kv);
        account.spend_public = primary.spend_public;
      }

      crypto::secret_key blinding{};
      const auto address_spend = secrets ?
        source.recipient.get_spend_public(account, secrets->sga) :
        source.recipient.get_spend_public(primary, flex_key);

      ::carrot::make_carrot_contextualized_sender_receiver_secret(shared.data, de, context, out.context);
      ::carrot::make_carrot_amount_blinding_factor(out.context, source.spend_meta.amount, address_spend, type, blinding);

      out.binding.commitment = ::carrot::commit_carrot_amount(source.spend_meta.amount, blinding);
      out.binding.amount = ::carrot::encrypt_carrot_amount(source.spend_meta.amount, out.context, source.pub);
    }
    else
    {
      static_assert(sizeof(source.spend_meta.amount) <= sizeof(out.binding.amount));
      out.binding.commitment = ::carrot::commit_carrot_amount(source.spend_meta.amount, rct2sk(rct::identity()));
      std::memcpy(std::addressof(out.binding.amount), std::addressof(source.spend_meta.amount), sizeof(source.spend_meta.amount));
    }
    return out;
  }

  //std::optional<output_binding> output_binding::generate(const db::output& source, const db::account_address& primary, const crypto::secret_key& balance_key, const balance_secrets& secrets)

  std::optional<crypto::key_image> get_image(const db::output& source, const output_binding& binding, const ::carrot::key_image_device& imager)
  {
    try
    {
      if (!source.is_carrot())
        return std::nullopt;
 
      if (unpack(source.extra).first & db::coinbase_output)
      {
        return imager.derive_key_image(
          ::carrot::CarrotCoinbaseOutputOpeningHintV1{
            ::carrot::CarrotCoinbaseEnoteV1{
              source.pub,
              source.spend_meta.amount,
              source.anchor,
              binding.view_tag,
              ::carrot::raw_byte_convert<mx25519_pubkey>(source.spend_meta.tx_public),
              std::uint64_t(source.link.height)
            },
            ::carrot::AddressDeriveType::Carrot
          }
        );
      }

      return imager.derive_key_image(
        ::carrot::CarrotOutputOpeningHintV1{
          ::carrot::CarrotEnoteV1{
            source.pub,
            binding.commitment,
            binding.amount,
            source.anchor,
            binding.view_tag,
            ::carrot::raw_byte_convert<mx25519_pubkey>(source.spend_meta.tx_public),
            source.binding.first_image
          },
          std::nullopt,
          ::carrot::subaddress_index_extended{
            {std::uint32_t(source.recipient.maj_i), std::uint32_t(source.recipient.min_i)},
            ::carrot::AddressDeriveType::Carrot
          }
        }
      );
    }
    catch (const ::carrot::device_error& e)
    {
      MWARNING("Failed to compute key image: " << e.what());
    }

    return std::nullopt;
  }

  std::optional<crypto::key_image> get_image(const db::output& source, const output_binding& binding, const db::account_address& primary, const crypto::secret_key& balance_key, const balance_secrets& secrets)
  {
    const auto account_view_public = get_account_view_public(primary.spend_public, secrets.kv);
    const auto incoming_device = std::make_shared<::carrot::view_incoming_key_ram_borrowed_device>(secrets.kv);
    const auto image_device = std::make_shared<::carrot::generate_image_key_ram_borrowed_device>(secrets.kgi);
    const auto generate_device = std::make_shared<::carrot::generate_address_secret_ram_borrowed_device>(secrets.sga);
    const auto carrot_device = std::make_shared<::carrot::carrot_hierarchy_address_device>(
      generate_device, primary.spend_public, account_view_public, primary.view_public
    );
    const auto hybrid_device = std::make_shared<::carrot::hybrid_hierarchy_address_device>(
      carrot_device, nullptr
    );
    const auto balance_device = std::make_shared<::carrot::view_balance_secret_ram_borrowed_device>(balance_key);
    const ::carrot::key_image_device_composed final_device{
      image_device, hybrid_device, balance_device, incoming_device
    };

    return get_image(source, binding, final_device);
  }
}} // lws // carrot

