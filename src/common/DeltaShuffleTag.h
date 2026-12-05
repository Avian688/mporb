// SPDX-License-Identifier: LGPL-3.0-or-later
#ifndef INET_DELTA_SHUFFLE_TAG_H
#define INET_DELTA_SHUFFLE_TAG_H
#include <cstdint>
#include "inet/common/TagBase.h"
namespace inet {
// Forward-only rates in payload bytes/s; see the Delta rate codec.
class DeltaShuffleTag : public TagBase {
  public:
    uint16_t subflowRateCode = 0, connectionRateCode = 0;
    int sharedLinkId = -1;
    uint16_t sharedRateCode = 0;

    uint16_t rateCodeForLink(int linkId) const {
        return sharedLinkId > 0 && sharedLinkId == linkId ? sharedRateCode : subflowRateCode;
    }

    virtual DeltaShuffleTag *dup() const override { return new DeltaShuffleTag(*this); }
    virtual void parsimPack(cCommBuffer *b) const override {
        TagBase::parsimPack(b);
        b->pack(subflowRateCode); b->pack(connectionRateCode);
        b->pack(sharedLinkId); b->pack(sharedRateCode);
    }
    virtual void parsimUnpack(cCommBuffer *b) override {
        TagBase::parsimUnpack(b);
        b->unpack(subflowRateCode); b->unpack(connectionRateCode);
        b->unpack(sharedLinkId); b->unpack(sharedRateCode);
    }
};
}
#endif
