// SPDX-License-Identifier: BSD-2-Clause-Patent
// Synthetic H4 packets, including both AD layouts measured with a separate
// receiver. No captured identifiers or manufacturer values.
using Frame = std::vector<uint8_t>;
using Radio = Tb710fuBtVscShim;
static Frame delivered;
static size_t deliverShort(const uint8_t *data, size_t n) {
    const size_t part = n > 3 ? 3 : n;
    delivered.insert(delivered.end(),data,data+part);
    return part;
}
static Frame receive(Radio &radio, const Frame &bytes) {
    for (auto b : bytes) assert(radio.receiveByte(b));
    delivered.clear();
    while (radio.rxLen) radio.drainRx(deliverShort);
    return delivered;
}
static Frame sendFrame(Radio &radio,uint16_t opcode,Frame body={},bool ok=true) {
    wire={1,uint8_t(opcode),uint8_t(opcode>>8),uint8_t(body.size())};
    wire.insert(wire.end(),body.begin(),body.end());
    pos=0;
    for (limit=1; limit<wire.size(); ++limit) assert(!radio.pullFrame(take));
    assert(radio.pullFrame(take)==1 && pos==limit);
    const Frame sent(radio.txBuf,radio.txBuf+radio.txHave);
    assert(radio.pullFrame(take)==1);
    radio.consumeForwarded(ok);
    return sent;
}
static Frame localError(Radio &s, uint16_t op, Frame body) {
    wire={1,uint8_t(op),uint8_t(op>>8),uint8_t(body.size())};
    wire.insert(wire.end(),body.begin(),body.end());
    pos=0;limit=wire.size();
    assert(s.pullFrame(take)==2 && pos==limit);
    return receive(s,{});
}
static Frame ack(Radio &s, uint16_t op,uint8_t status=0) {
    return receive(s,{4,14,4,1,uint8_t(op),uint8_t(op>>8),status});
}
static Frame report(uint16_t flags, Frame ad,uint8_t addr=0) {
    Frame v = {uint8_t(flags),uint8_t(flags>>8),addr,1,2,3,4,5,6,1,
               uint8_t(flags&16?0:1),0,0,230,0,0,0,0,0,0,0,0,0,uint8_t(ad.size())};
    v.insert(v.end(),ad.begin(),ad.end());
    return v;
}
static Frame reports(const std::vector<Frame> &parts) {
    Frame batch = {4,62,0,13,uint8_t(parts.size())};
    for (const auto &p:parts) batch.insert(batch.end(),p.begin(),p.end());
    assert(batch.size()<=258);
    batch[2]=uint8_t(batch.size()-3);
    return batch;
}
static Frame penAD(bool extra) {
    Frame v={3,25,0xc7,3,2,1,6,3,3,0x12,0x18};
    if (extra) {
        v[7]=5; v.insert(v.end(),{0x9d,0xfc,16,0xff});
        for (unsigned j=0;j<15;++j) v.push_back(uint8_t(0xf0+j));
    }
    const char name[]="Lenovo Tab Pen Pro";
    v.insert(v.end(),{19,9});
    v.insert(v.end(),name,name+sizeof(name)-1);
    assert(v.size()==(extra?50:31));
    return v;
}
static void extendedDiscovery() {
    Radio r={}; r.reset();
    r.le.requested=true;
    Frame scan = {1,0x20,0,0x18,0,1,0};
    const Frame oldScan={1,11,32,7,1,32,0,24,0,0,0};
    // Missing extension support, explicit opt-out, or a native host.
    assert(sendFrame(r,0x200b,scan)==oldScan);
    assert(r.le.path==Tb710fuBtExtended::Legacy);
    r.le.feature=r.le.commands=true;
    assert(sendFrame(r,0x200b,scan)==oldScan);
    assert(ack(r,0x0c03,1).back()==1 && r.le.path==Tb710fuBtExtended::Legacy);
    ack(r,0x0c03); r.le.requested=false;
    assert(sendFrame(r,0x200b,scan)==oldScan);
    ack(r,0x0c03); r.le.requested=true;
    const Frame nativeScan={1,0x41,32,8,0,0,1,1,32,0,16,0};
    assert(sendFrame(r,0x2041,{0,0,1,1,32,0,16,0})==nativeScan);
    auto real=reports({report(1,penAD(true))});
    assert(receive(r,real)==real && r.le.path==Tb710fuBtExtended::Native);
    r.reset(); r.le.requested=true;
    Frame supported={4,14,68,1,2,16,0};
    supported.resize(71,0);
    supported[7+36]=0x3e; supported[7+37]=0xe0;
    Frame fixed=supported;fixed[7+18]|=12;
    assert(receive(r,supported)==fixed && r.le.commands);
    supported[7+37]=0x60;
    receive(r,supported);assert(!r.le.commands);
    supported[7+37]=0xe0;receive(r,supported);
    receive(r,{4,14,12,1,3,32,0,0,0x10,0,0,0,0,0,0});
    assert(r.le.available());
    auto mask=sendFrame(r,0x2001,{3,4,0,0,0,0,0,0});
    assert((mask[5]&0x12)==0x12);
    assert(ack(r,0x2001).back()==0);
    assert(sendFrame(r,0x200b,scan)==Frame({1,65,32,8,0,0,1,1,32,0,24,0}));
    assert(ack(r,0x2041)==Frame({4,14,4,1,11,32,0}));
    assert(sendFrame(r,0x200c,{1,0})==Frame({1,66,32,6,1,0,0,0,0,0}));
    assert(ack(r,0x2042)==Frame({4,14,4,1,12,32,0}));
    assert(r.le.scanPolicy==scan[6] && r.le.scanStarts==1);
    for (bool extra:{false,true}) {
        const auto src=reports({report(1,penAD(extra))});
        Frame wanted={4,62,43,2,1,0,0,1,2,3,4,5,6,31,2,1,6,3,25,199,3,3,uint8_t(extra?2:3),18,24,19,9};
        const char name[]="Lenovo Tab Pen Pro";
        wanted.insert(wanted.end(),name,name+sizeof(name)-1); wanted.push_back(230);
        for (size_t cut=1;cut<src.size();++cut) {
            Radio split=r;
            assert(receive(split,Frame(src.begin(),src.begin()+cut)).empty());
            assert(receive(split,Frame(src.begin()+cut,src.end()))==wanted);
        }
        assert(receive(r,src)==wanted);
    }
    assert(r.le.penReports==2);
    {
        // Only a live dock comparison narrows the manual picker. The HCI
        // bytes use the same order as the six bytes following 84 01.
        Radio matched=r;
        matched.le.compareDock=[](const uint8_t *addr) -> int {
            const uint8_t ask[]={0x84,1,1,2,3,4,5,6};
            return memcmp(addr,ask+2,6)==0 ? 1 : -1;
        };
        const Frame exact = receive(matched,real);
        assert(exact.size()==46 && matched.le.dockMatches==1);
        Frame other=real; other[8]=6; other[13]=1;
        assert(receive(matched,other).empty() && matched.le.dockOther==1);
        assert(receive(r,other).size()==46);
        other[7]=1; // random address is not a public comparison
        assert(receive(matched,other).size()==46 && matched.le.dockOther==1);
        Frame shortName=penAD(false);
        shortName[11]=15;shortName[12]=8;shortName.resize(27);
        const Frame partial=reports({report(1,shortName)});
        assert(receive(r,partial).empty());
        const Frame kept=receive(matched,partial);
        assert(kept.size()==42 && kept[13]==27 && kept[25]==15 && kept[26]==8);
        assert(matched.le.dockMatches==2);
        Frame complete={4,62,19,1,0,9,0,0,0,1,2,3,4,5,6,12,0,0,0,100,0,1};
        assert(receive(matched,complete)==complete && matched.le.dockLinks==1);
        complete[4]=12; receive(matched,complete);
        complete[4]=0;complete[7]=1;receive(matched,complete);
        complete[7]=0;complete[9]=7;receive(matched,complete);
        assert(matched.le.dockLinks==1);
        matched.le.compareDock=[](const uint8_t *addr) -> int {
            return addr[0]==1 ? 2 : -2;
        };
        other[7]=0;
        assert(receive(matched,real).size()==46 && matched.le.tipMatches==1);
        assert(receive(matched,other).empty() && matched.le.tipOther==1);
        assert(receive(matched,partial).size()==42 && matched.le.tipMatches==2);
        assert(receive(matched,complete)==complete && !matched.le.tipLinks);
        complete[9]=1;
        assert(receive(matched,complete)==complete && matched.le.tipLinks==1);
        complete[4]=12; receive(matched,complete);
        complete[4]=0; complete[7]=1; receive(matched,complete);
        complete[7]=0; complete[8]=1; receive(matched,complete);
        assert(matched.le.tipLinks==1 && matched.le.dockLinks==1);
        assert(matched.le.dockMatches==2 && matched.le.dockOther==1);
        assert(receive(matched,reports({report(19,{2,1,6})})).size()==18);
    }
    Frame wrong=penAD(true); wrong.back()='x';
    Frame noHid=penAD(false); noHid[9]=0x0f;
    Frame noPen=penAD(true); noPen[2]=0xc2;
    assert(receive(r,reports({report(1,wrong),report(1,noHid),report(1,noPen)})).empty());
    for (unsigned flags:{0u,2u,3u,5u,0x21u,0x41u,0x81u,0x101u})
        assert(receive(r,reports({report(uint16_t(flags),penAD(false))})).empty());
    assert(receive(r,reports({report(1,penAD(true),0xff)})).empty());
    Frame broken=real; broken[4]=2; assert(receive(r,broken).empty());
    broken=real; broken[28]=230; assert(receive(r,broken).empty());
    for (size_t i=0;i<real.size();++i) {
        Frame shortEvent(real.begin(),real.begin()+i);
        if (i>=3) shortEvent[2]=uint8_t(i-3);
        assert(!r.le.event(shortEvent.data(),shortEvent.size()));
    }
    const Frame regular={2,1,6};
    const Frame old={4,62,15,2,1,0,0,1,2,3,4,5,6,3,2,1,6,230};
    const auto mix=reports({report(19,regular),report(1,penAD(true)),
                            report(1,wrong),report(0x1b,regular)});
    Frame expected=old;
    const auto single=receive(r,real);
    expected.insert(expected.end(),single.begin(),single.end());
    auto rsp=old;rsp[5]=4;
    expected.insert(expected.end(),rsp.begin(),rsp.end());
    assert(receive(r,mix)==expected);
    for (uint8_t kind : {0x10,0x12,0x13,0x15,0x1a,0x1b}) {
        auto legacy=receive(r,reports({report(kind,regular)}));
        assert(legacy.size()==old.size());
        assert(legacy[5]==(kind==0x10?3:kind==0x12?2:kind==0x13?0:kind==0x15?1:4));
    }
    Frame acl={2,1,0,7,0,4,0xfd,0xfe,0xfc,4,14,3};
    Frame multi=acl;multi.insert(multi.end(),real.begin(),real.end());multi.insert(multi.end(),acl.begin(),acl.end());
    Frame composite=acl;composite.insert(composite.end(),single.begin(),single.end());composite.insert(composite.end(),acl.begin(),acl.end());
    assert(receive(r,multi)==composite);
    Frame create={16,0,8,0,0,0,1,2,3,4,5,6,0,6,0,12,0,0,0,100,0,0,0,0,0};
    assert(sendFrame(r,0x200d,create)==Frame({1,67,32,26,0,0,0,1,2,3,4,5,6,1,16,0,8,0,6,0,12,0,0,0,100,0,0,0,0,0}));
    assert(receive(r,{4,15,4,0,2,67,32})==Frame({4,15,4,0,2,13,32}));
    Frame conn={4,62,31,10,0,9,0,0,0,1,2,3,4,5,6};
    conn.resize(27,0);conn.insert(conn.end(),{12,0,0,0,100,0,1});
    assert(receive(r,conn)==Frame({4,62,19,1,0,9,0,0,0,1,2,3,4,5,6,12,0,0,0,100,0,1}));
    assert(r.findLeConn(9,false));
    sendFrame(r,0x200d,create);
    assert(receive(r,{4,15,4,12,1,67,32})==Frame({4,15,4,12,1,13,32}));
    assert(r.le.errors==1 && r.le.lastError==0x20430c);
    sendFrame(r,0x200b,scan,false);
    assert(!r.le.pending.wire && ack(r,0x2041)[4]==65);
    r.changeTtySession();assert(r.le.path==Tb710fuBtExtended::Converted);
    assert(sendFrame(r,0x2005,{1,2,3,4,5,6})[1]==5);
    ack(r,0x2005); assert(r.le.randomValid);
    Frame params={32,0,64,0,0,1,0,0,0,0,0,0,0,7,0};
    auto p=sendFrame(r,0x2006,params);
    assert(p.size()==29 && p[1]==54 && p[5]==0x13 && p[14]==1);
    assert(receive(r,{4,14,5,2,54,32,0,3})==Frame({4,14,4,2,6,32,0}));
    assert(sendFrame(r,0x200a,{1})==Frame({1,53,32,7,0,1,2,3,4,5,6}));
    assert(r.pullFrame(take)==0 && ack(r,0x2035).empty());
    assert(r.pullFrame(take)==1 && Frame(r.txBuf,r.txBuf+r.txHave)==Frame({1,57,32,6,1,1,0,0,0,0}));
    r.consumeForwarded();
    assert(ack(r,0x2039)==Frame({4,14,4,1,10,32,0}));
    assert(sendFrame(r,0x200a,{0})==Frame({1,57,32,6,0,1,0,0,0,0}));
    ack(r,0x2039);
    sendFrame(r,0x200a,{1});
    assert(ack(r,0x2035,12)==Frame({4,14,4,1,10,32,12}) && !r.le.ready);
    ack(r,0x0c03);
    assert(!r.le.randomValid && !r.le.setValid);
    Frame data={3,2,1,6}; data.resize(32,0);
    assert(sendFrame(r,0x2008,data)[1]==54);
    assert(receive(r,{4,14,5,1,54,32,0,1}).empty());
    assert(r.pullFrame(take)==1 && Frame(r.txBuf,r.txBuf+r.txHave)==Frame({1,55,32,7,0,3,0,3,2,1,6}));
    r.consumeForwarded();
    assert(ack(r,0x2037)==Frame({4,14,4,1,8,32,0}));
    assert(sendFrame(r,0x2009,data)[1]==56);
    ack(r,0x2038);
    ack(r,0x0c03);
    assert(sendFrame(r,0x2007)[1]==54);
    assert(receive(r,{4,14,5,1,54,32,0,254})==Frame({4,14,5,1,7,32,0,254}));
    assert(localError(r,0x2007,{})==Frame({4,14,5,1,7,32,0,254}));
    assert(localError(r,0x200d,{0})==Frame({4,15,4,0x12,1,13,32}));

    // Queries for advertising resources do not select a native host scanner.
    ack(r,0x0c03);
    sendFrame(r,0x203b);receive(r,{4,14,5,1,59,32,0,1});
    assert(sendFrame(r,0x2001,{3,4,0,0,0,0,0,0})[5]&16);
    assert(!r.le.maskSet); ack(r,0x2001);
    sendFrame(r,0x2001,Frame(8,0));
    ack(r,0x2001,12);
    assert(r.le.reports && r.le.directed);
    scan[6]=2;
    assert(sendFrame(r,0x200b,scan)[1]==65);
    ack(r,0x2041);
    auto dr=report(0x15,{});
    dr[16]=0xfe; dr[17]=44;
    assert(receive(r,reports({dr}))==Frame({4,62,18,11,1,1,0,1,2,3,4,5,6,1,44,0,0,0,0,0,230}));
    assert(receive(r,real)==single);
    // A full 258-byte event coalesced with link-ready events must not
    // consume the head of the next H4 frame under short TTY writes.
    Frame many={4,0xff,255};many.resize(258,4);
    assert(receive(r,Frame(many.begin(),many.end()-1)).empty());
    Frame tail={many.back()};
    const Frame remote={4,62,12,4,0,9,0,0x20,1,0,0,0,0,0,0};
    tail.insert(tail.end(),remote.begin(),remote.end());
    tail.insert(tail.end(),real.begin(),real.end());
    r.hasLeFeatures=false;
    const Frame full=receive(r,tail);
    assert(full.size()==many.size()+remote.size()+23+single.size());
    assert(Frame(full.begin(),full.begin()+258)==many);
    assert(Frame(full.end()-single.size(),full.end())==single);
    assert(full[276]==7 && full[290]==12);

    // A successful advertising preamble that used the last controller
    // credit cannot send its data until an HCI credit update.
    ack(r,0x0c03);
    assert(sendFrame(r,0x2009,data)[1]==54);
    assert(receive(r,{4,14,5,0,54,32,0,1}).empty());
    assert(r.le.waitCredit && !r.pullFrame(take));
    assert(receive(r,{4,14,3,1,0,0}).empty());
    assert(r.pullFrame(take)==1 && r.txBuf[1]==56);
    r.consumeForwarded();ack(r,0x2038);
    params[4]=1;params[5]=0;
    assert(sendFrame(r,0x2006,params)[5]==0x1d);
    receive(r,{4,14,5,1,54,32,0,2});
    assert(sendFrame(r,0x200a,{1})==Frame({1,57,32,6,1,1,0,128,0,0}));
    ack(r,0x2039);
    // A new TTY may not accidentally claim a late reply from the old TTY.
    sendFrame(r,0x200b,scan);r.changeTtySession();
    assert(localError(r,0x200b,scan)==Frame({4,14,4,1,11,32,12}));
    assert(ack(r,0x2041).empty() && !r.le.retired && r.le.scanPolicy==2);
    sendFrame(r,0x200b,scan);
    r.curTimeNs+=2000000001ull;
    assert(!r.pullFrame(take) && r.le.retired);
    assert(ack(r,0x2041).empty());
    const Frame rst={4,14,4,1,3,12,0};
    for (size_t split=0; split<rst.size(); ++split) {
        Radio copy=r;
        assert(receive(copy,Frame(rst.begin(),rst.begin()+split)).empty());
        copy.changeTtySession();
        for (size_t i=split;i<rst.size();++i) {
            if (!copy.discardPreviousByte(rst[i])) copy.dormantByte(rst[i]);
        }
        assert(!copy.le.setValid && copy.le.path==Tb710fuBtExtended::Unselected && !copy.rxLen);
    }
    Radio early={}; early.reset();
    sendFrame(early,0x2005,{1,2,3,4,5,6});ack(early,0x2005);
    assert(early.le.randomValid);
    sendFrame(early,0x2001,{3,0,0,0,0,0,0,0});ack(early,0x2001);
    early.le.feature=early.le.commands=early.le.requested=true;
    assert(sendFrame(early,0x200b,scan)[1]==11);
    puts("extended discovery: command family, pen layouts, splits, mixed H4, connection, advertiser, credits, sessions passed");
}
