//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Lesser General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU Lesser General Public License for more details.
//
// You should have received a copy of the GNU Lesser General Public License
// along with this program.  If not, see http://www.gnu.org/licenses/.
//

#include "MpOrbConnection.h"
#include "MpOrbArrivalScheduler.h"
#include "MpOrbIntScheduler.h"
#include "MpOrbUtilizationScheduler.h"
#include "inet/transportlayer/tcp/TcpSendQueue.h"

namespace inet {
namespace tcp {

Define_Module(MpOrbConnection);

namespace {
constexpr const char *MPORB_META_ALGORITHM = "MpTcpMetaCubic";
}

bool MpOrbConnection::hasAcknowledgedDeltaPayload(uint32_t minimumBytes)
{
    if (!deltaAdmissionReached) {
        // The meta send queue is retired by cumulative DATA_ACKs. Its start
        // excludes FIN, and the first payload DSN excludes SYN.
        const uint32_t firstPayloadDsn = state->iss + 1;
        const uint32_t acknowledgedThrough = sendQueue->getBufferStartSeq();
        deltaAdmissionReached = seqGE(acknowledgedThrough, firstPayloadDsn) &&
                acknowledgedThrough - firstPayloadDsn >= minimumBytes;
    }
    return deltaAdmissionReached;
}

std::unique_ptr<MpTcpPacketScheduler> MpOrbConnection::createPacketScheduler(const char *mode)
{
    // Keep the former name as an alias for existing user INIs.
    if (mode != nullptr && (std::string(mode) == "intInformed" || std::string(mode) == "intBurst"))
        return std::make_unique<MpOrbIntScheduler>(this);
    if (mode != nullptr && std::string(mode) == MpOrbUtilizationScheduler::MODE)
        return std::make_unique<MpOrbUtilizationScheduler>(this);
    if (mode != nullptr && std::string(mode) == MpOrbArrivalScheduler::MODE) {
        auto scheduler = std::make_unique<MpOrbArrivalScheduler>(this);
        arrivalScheduler = scheduler.get();
        return scheduler;
    }
    return MpTcpConnection::createPacketScheduler(mode);
}

uint32_t MpOrbConnection::getSegment(uint32_t bytes)
{
    // Data that only silent paths hold goes out again before new data.
    if (arrivalScheduler != nullptr && getPendingRecoveryBytes() == 0)
        arrivalScheduler->findSilentData(recoveryDsn, recoveryEndDsn);
    return MpTcpConnection::getSegment(bytes);
}

simtime_t MpOrbConnection::getMetaRexmitDelay() const
{
    const simtime_t silent = arrivalScheduler != nullptr ? arrivalScheduler->getNextSilentTime() : SIMTIME_MAX;
    return silent < SIMTIME_MAX ? silent - simTime() : MpTcpConnection::getMetaRexmitDelay();
}

void MpOrbConnection::processMetaRexmitTimer()
{
    if (arrivalScheduler == nullptr) {
        MpTcpConnection::processMetaRexmitTimer();
        return;
    }
    // Only runs the scheduler, because getSegment() already offers the data of silent paths again.
    packetScheduler->pushPendingData(state->snd_mss);
    armMetaRexmitTimer(false);
}

void MpOrbConnection::process_OPEN_ACTIVE(TcpEventCode& event, TcpCommand *tcpCommand, cMessage *msg)
{
    auto *openCmd = check_and_cast<TcpOpenCommand *>(tcpCommand);
    // MpOrb runs the Orb flavour on the subflows; keep the meta connection on the
    // lightweight MPTCP meta algorithm regardless of the user-facing tcpAlgorithmClass.
    openCmd->setTcpAlgorithmClass(MPORB_META_ALGORITHM);

    MpTcpConnection::process_OPEN_ACTIVE(event, tcpCommand, msg);
}

void MpOrbConnection::process_OPEN_PASSIVE(TcpEventCode& event, TcpCommand *tcpCommand, cMessage *msg)
{
    auto *openCmd = check_and_cast<TcpOpenCommand *>(tcpCommand);
    // Passive meta sockets use the same meta-side algorithm as active ones.
    openCmd->setTcpAlgorithmClass(MPORB_META_ALGORITHM);

    MpTcpConnection::process_OPEN_PASSIVE(event, tcpCommand, msg);
}

} // namespace tcp
} // namespace inet
