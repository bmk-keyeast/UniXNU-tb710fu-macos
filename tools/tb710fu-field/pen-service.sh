#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Read-only. Compare the built-in pen and the live event service after a boot.
set -eu
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
match='{"VendorID":6127,"ProductID":7,"PrimaryUsagePage":13,"PrimaryUsage":2,"Transport":"SPI","Product":"TB710FU Stylus"}'

pair() {
    listing=$(hidutil list --matching "$match") || return
    printf '%s\n' "$listing" | awk '
        /^0x/ {
            if ($1!="0x17ef" || $2!="0x7" || $4!=13 || $5!=2 || $7!="SPI" ||
                $9!="TB710FU" || $10!="Stylus" || $6 !~ /^0x[0-9a-fA-F]+$/) exit 2
            if ($8=="AppleUserHIDEventService" && $11=="AppleUserHIDEventDriver") s=$6
            if ($8=="Tb710fuHidDevice") d=$6
            n++
        }
        END {if (n!=2 || !d || !s || d==s) exit 2; print d, s}'
}
threshold() {
    ioreg -l -r -w0 -c "$1" | awk -v id="$2" '
        /^\+-o / {p=index($0, "id " id ",")!=0; if (p) n++}
        p && /^  \|   "DigitizerTipThreshold" = [0-9]+$/ {top=$NF; t++}
        p && /^  \|   "HIDEventServiceProperties" = / {
            if (match($0, /"DigitizerTipThreshold"=[0-9]+[,}]/)) {
                nested=substr($0,RSTART,RLENGTH-1)
                sub(/.*=/,"",nested)
                m++
            }
        }
        END {
            if(n!=1 || t>1 || m>1 || top+0>100 || nested+0>100) exit 3
            print "direct=" (t ? top : "absent"), "nested=" (m ? nested : "absent")
        }'
}

chain() {
    tree=$(ioreg -l -r -w0 -c Tb710fuHidDevice) || return
    printf '%s\n' "$tree" | awk -v device="$1" -v service="$2" '
        function exactNode(line, class, id) {
            if (!match(line,/ <class [^<>]*> *$/)) return 0
            return index(substr(line,RSTART,RLENGTH), " <class " class ", id " id ",") == 1
        }
        function remember(owner, key, value) {
            if ((owner,key) in values) bad=1
            if (key ~ /^threshold/) {
                if (value !~ /^[0-9]+$/ || value+0>100) bad=1
                value=value+0
            } else if (value!="Yes" && value!="No") bad=1
            values[owner,key]=value
        }
        # ioreg may contain nested dictionaries and quoted strings. Only read
        # the immediate key of the specifically named dictionary on this node.
        function dictionary(text, key, owner, field,    i,j,c,depth,rest,value) {
            if (substr(text,1,1)!="{") {bad=1; return}
            depth=1
            for (i=2;i<=length(text);i++) {
                c=substr(text,i,1)
                if (c=="\"") {
                    j=i+1
                    while (j<=length(text) && substr(text,j,1)!="\"") {
                        if (substr(text,j,1)=="\\") j++
                        j++
                    }
                    if (j>length(text)) {bad=1; return}
                    rest=substr(text,j+1)
                    if (depth==1 && substr(text,i+1,j-i-1)==key && rest~/^ *=/) {
                        sub(/^ *= */, "", rest)
                        if (!match(rest,/^(Yes|No|[0-9]+) *[,}]/)) {bad=1; return}
                        value=substr(rest,1,RLENGTH-1)
                        sub(/ *$/, "", value)
                        remember(owner,field,value)
                    }
                    i=j
                } else if (c=="{" || c=="(") depth++
                else if (c=="}" || c==")") {
                    if (--depth==0) {
                        if (c!="}" || substr(text,i+1)!~/^ *$/) bad=1
                        return
                    }
                }
            }
            bad=1
        }
        function value(owner,key) {return (owner,key) in values ? values[owner,key] : "absent"}
        function printNode(label,owner) {
            print label, "thresholdDirect=" value(owner,"thresholdDirect"),
                         "thresholdNested=" value(owner,"thresholdNested"),
                         "dispatchDirect=" value(owner,"dispatchDirect"),
                         "dispatchNested=" value(owner,"dispatchNested")
        }
        match($0,/^[ |]*\+-o /) {
            depth=RLENGTH-4
            owner=""
            isService=exactNode($0,"AppleUserHIDEventService",service)
            if (isService) serviceCount++
            if (depth==0) {
                root=exactNode($0,"Tb710fuHidDevice",device)
                interface=""
                if (root) {rootCount++; owner="device"}
            } else if (depth==2) {
                interface=""
                if (root && $0~/ <class IOHIDInterface, id 0x[0-9a-fA-F]+,[^<>]*> *$/) {
                    interface="interface" ++interfaces
                    owner=interface
                }
            } else if (depth==4 && root && interface && isService) {
                boundInterface=interface
                linked++
                owner="service"
            }
            next
        }
        owner && match($0,/^[ |]*\|   "/) && RLENGTH-7==depth {
            prop=substr($0,RLENGTH)
            if (sub(/^"DigitizerTipThreshold" = /,"",prop))
                remember(owner,"thresholdDirect",prop)
            else if (sub(/^"DigitizerCollectionDispatch" = /,"",prop))
                remember(owner,"dispatchDirect",prop)
            else if (sub(/^"HIDEventServiceProperties" = /,"",prop))
                dictionary(prop,"DigitizerTipThreshold",owner,"thresholdNested")
            else if (sub(/^"Digitizer" = /,"",prop))
                dictionary(prop,"collectionDispatch",owner,"dispatchNested")
        }
        END {
            if (bad || rootCount!=1 || serviceCount!=1 || linked!=1) exit 3
            printNode("pen-device","device")
            printNode("pen-interface",boundInterface)
            printNode("pen-service","service")
        }'
}

case "$#:${1-}" in
    0:) ;;
    1:--chain)
        ids=$(pair)
        set -- $ids
        result=$(chain "$1" "$2") || { echo 'Unable to verify the pen service chain' >&2; exit 3; }
        [ "$(pair)" = "$ids" ] || exit 4
        printf '%s\n' "$result"
        exit ;;
    *) echo 'Usage: sh pen-service.sh [--chain]' >&2; exit 2 ;;
esac

ids=$(pair)
set -- $ids
device=$(threshold Tb710fuHidDevice "$1")
service=$(threshold AppleUserHIDEventService "$2")
[ "$(pair)" = "$ids" ] || exit 4
echo "pen-device $device"
echo "pen-service $service"
