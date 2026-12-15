#ifndef IOTDATA_NODE_CONTENT_MANIFEST_H
#define IOTDATA_NODE_CONTENT_MANIFEST_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_content_manifest.h - what this node knows is ON OFFER, which is a different question
// from what it is holding. NOTES_CONTENT §3.
//
// The two halves of content are the MANIFEST -- advertising a transfer, with the metadata that lets
// the other end decide whether it wants it -- and the TRANSFER itself. iotdata_node_content.h is
// the store and knows only bytes; this is the offers, and it is the half that says what those bytes
// ARE: how many of them there should be, what they must hash to, how they are wrapped, what they
// are called, and for how long the offer stands.
//
// WHY NOT IN iotdata_node_content.h, which is where the bytes live. The store is deliberately free
// of this library: it is written against a backend and nothing else, and is tested on a host with
// no protocol in sight. A manifest is protocol through and through -- its codec, its expiry
// semantics and its revocation sentinel are all iotdata_node.h's -- so putting the table there
// would cost the store the one property that makes it cheap to test. The split is the same one
// iotdata_node_content_control.h already makes for the CONTROL words.
//
// REQUIRES, from the includer and in this order: iotdata_node.h (the codec and the sentinels),
// device/d_module_filestore.h, device/d_format.h (snprintf_inline), iotdata_node_content.h and
// iotdata_node_status.h -- the last of those because the VOLUME summary at the end of this file
// fills a STATUS group, which is the same direction the mesh module fills its own one in: the
// module that can see the facts owns the filling, and STATUS owns the struct.
// Nothing here includes them, for the reason the rest of the node layer does not either.
//
// -----------------------------------------------------------------------------------------------------------------------------------------
// TWO WAYS IN AND ONE CODE PATH, which is the shape iotdata_node_content_announce() has and for
// the same reason: a manifest that arrives over the air and one an operator authors must not be
// two implementations of "this is what that id is".
//
//     author()    the operator names what the bytes cannot say -- the name, the encoding, the
//                 expiry, the signature stream -- and the SIZE AND HASH COME FROM THE STORE. There
//                 is nothing to mistype that matters, and a manifest for a file this node is not
//                 holding, or is holding only part of, is refused rather than invented.
//
//                 IT TAKES ANY SIGNATURE ID, 0 INCLUDED, and that is deliberate: §3 makes the
//                 field mandatory to PROVIDE, and the place that provides is the command, not
//                 this. The control vocabulary's parser and the control tool have no default for
//                 it and refuse to build an offer without one, so by the time a value arrives
//                 here somebody has stated it -- possibly as `self`, which is how a signature
//                 stream's own manifest says it names none. Enforcing it a second time here would
//                 also reject what arrives over the air, which is not ours to judge.
//
//     on_wire()   a MANIFEST TLV arrived. Parsed, then the same apply().
//
// AUTHORING IS WHAT MAKES THE GATEWAY AN ADVERTISER. §3 leaves provisioning out of the protocol --
// "how a content-id comes to exist is NOT the protocol's business" -- which left the manifest with
// no source at all: the store is files named as ids and nothing else. So the source is a person,
// reached either by a console or by a CONTROL command over MQTT, and the fields they supply are
// exactly the ones no amount of reading the file would reveal.
//
// -----------------------------------------------------------------------------------------------------------------------------------------
// ONLY THE ADVERTISER ORIGINATES, AND THAT IS ENFORCED HERE
//
// §3 forbids a cache from re-stating an offer: the expiry is an offset from receipt and is NOT
// decremented when forwarded, so a relay that re-originated from its cache would extend the
// lifetime indefinitely. What keeps that safe is the constraint rather than any arithmetic, so
// advertise() refuses a row this node did not author. A node repeats an advertisement it heard by
// flooding the frame, which is the down path's job and not this module's.
//
// RE-ORIGINATION IS A REQUIREMENT, NOT AN OPTIMISATION. An advertisement's reach in time is the
// down path's broadcast slot expiry, not the manifest's own: once it ages out of the relays' slot
// tables nothing re-delivers it, so a node that joins, reboots or comes back into range after that
// cannot discover an offer that is sitting there indefinitely -- and an advertisement is not
// requestable, so it has no way to ask. Hence advertise() BUMPS THE GENERATION every time: the
// refresh interval has to be shorter than the slot expiry, which puts every refresh inside the
// dedup lifetime by construction, so a byte-identical re-advert would be thrown by every relay
// that still remembered the last one. The four idle bits of the shared header are what make the
// frame differ.
//
// -----------------------------------------------------------------------------------------------------------------------------------------
// EXPIRY IS KEPT AS STATED AND ANSWERED AS REMAINING
//
// The row holds the minutes the advertiser stated and the moment we heard it, never a deadline.
// That is what lets §13's two different meanings share one field: an advertisement STATES an
// expiry from receipt, and a `request(CONTENT)` response reports what it has OBSERVED remaining.
// A deadline would have thrown away the first.
//
// REVOCATION DESTROYS; EXPIRY MERELY FORGETS. §3 draws that line explicitly and it is the one
// asymmetry here: a revoked entry must actively evict the cached copy -- and destroy it rather than
// mark it, because a cache that survives a reboot and kept the revocation as a live flag comes back
// serving revoked bytes -- where an expired entry need only stop being forwarded. So a revocation
// deletes the content and the row; an expiry drops the row and leaves the bytes where they are.
//
// -----------------------------------------------------------------------------------------------------------------------------------------
// AN AUTHORED OFFER PERSISTS IN A SIDECAR; A HEARD ONE DOES NOT
//
// A HEARD offer is RAM and should be: its expiry is an offset on a monotonic clock, which means
// nothing across a restart, and the advertiser re-originates anyway. An AUTHORED one has to
// survive, or an operator re-types it every time a node reboots -- which is not hypothetical, it
// cost the first bench run its offer within minutes.
//
// SO WHAT A PERSON SAID GOES BESIDE THE CONTENT, through d_filestore_t's meta_write/meta_read. The
// reasoning for that home rather than a node state block is in the seam; the shape here is what
// matters: THE SIDECAR IS A MANIFEST TLV VALUE. The same packer that builds an advertisement writes
// it and the same parser reads it, so there is no second format to keep honest, no version byte,
// and the forward-compatibility rule (§3: a field appended after the name is skipped by a decoder
// that stops when it has consumed what it knows) applies to the stored copy for nothing.
//
// SIZE AND HASH ARE RE-DERIVED AND NEVER TRUSTED FROM IT. The sidecar is stored with them because
// that is what the pack emits, and restore reads them back out of the STORE instead -- so an offer
// always describes the bytes that are actually there, and a file that decayed or was replaced by
// hand cannot be advertised under a stale hash. That makes the restore O(n) in what is held, which
// is a boot cost and is why nothing but begin() does it.
//
// THE GENERATION IS THE ONE THING THAT MUST SURVIVE EXACTLY. After a restart a table starting from
// zero would re-use a generation that relays still remember, and a byte-identical advertisement is
// thrown by every one of them -- the precise failure the generation exists to prevent. So
// advertise() rewrites the sidecar when it bumps. That is a store write per origination, and
// originations are hours or days apart (§3: "a few frames a week"), so the cost is nothing.
//
// A STORE THAT CANNOT KEEP ONE leaves the two seam calls NULL, and then nothing is written and
// nothing is restored. Absent is a real answer: such a node simply behaves as it did before.
// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* How many distinct content-ids this node keeps an offer for -- §12's "manifests tracked". Offers,
   not files: a node can be holding bytes for an id it has no manifest for (a file put there by
   cable, or baked in) and can have a manifest for an id it holds nothing of, which is exactly the
   state a node is in between hearing an advertisement and deciding to fetch it. */
#ifndef IOTDATA_NODE_CONTENT_MANIFESTS_MAX
#define IOTDATA_NODE_CONTENT_MANIFESTS_MAX 8
#endif

/* §3 calls 32 bytes a recommendation and not a limit, and on the wire it is neither enforced nor
   needed -- the frame's own space is the only bound. A stored row has to pick a number, so this is
   that number and a longer name is TRUNCATED rather than refused: the name is descriptive, what it
   MEANS is the application's, and losing its tail is a worse listing rather than a wrong offer.
   The id, the size and the hash are what anything acts on, and none of them are affected. */
#ifndef IOTDATA_NODE_CONTENT_NAME_MAX
#define IOTDATA_NODE_CONTENT_NAME_MAX 32
#endif

/* The widest the union of the two sources can be: every file the store will show in one pass, plus
   every offer the table can hold. It sizes a gathered row listing and bounds the restore's
   snapshot of ids, so it is declared with the other dimensions rather than beside one use. */
#define IOTDATA_NODE_CONTENT_TABLE_MAX (IOTDATA_NODE_CONTENT_MANIFESTS_MAX + IOTDATA_NODE_CONTENT_SCAN_MAX)

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE SAFETY CAPS
//
// An offer is a statement by SOMEBODY ELSE that costs this node table space, airtime, and -- once
// the transfer exists -- flash and battery. §8 is explicit that the protocol has no authenticity:
// "anyone can advertise a content-id and serve garbage". None of these caps exist to make a
// correct advertiser work; they exist so an incorrect one cannot do damage. Every one of them is
// therefore applied by the RECEIVER, except the first, which is a guard on our own origination.
// -----------------------------------------------------------------------------------------------------------------------------------------

/* HOW OFTEN AN ADVERTISER RE-ORIGINATES ITS OWN OFFERS, and §3 makes this a REQUIREMENT rather
   than an optimisation. An advertisement's reach in time is the down path's BROADCAST SLOT EXPIRY,
   not the manifest's own: it is a broadcast down frame, so once it ages out of the relays' slot
   tables nothing re-delivers it to anybody. A node that joins the network, reboots, or comes back
   into range after that point cannot see an offer that is sitting there indefinitely -- and an
   advertisement is not requestable, so it has no way to ask. The cost of getting this wrong is a
   node that can never discover content that is right there.
 *
 * TWELVE HOURS, AND THE NUMBER IS BOUNDED AT BOTH ENDS. It has to be well SHORTER than the
   broadcast slot expiry (a week by default) or a late joiner never hears it. It also has to be
   long enough that SIXTEEN of them -- the whole four-bit generation -- outlast that same expiry,
   or a generation comes round again while a relay still remembers the frame that carried it and
   the refresh is deduped away. Twelve hours gives eight days against a seven-day lifetime, which
   is the narrower of the two constraints and the one that sets this.
 *
 * 0 TURNS IT OFF, for a node that would rather be asked. */
#ifndef IOTDATA_NODE_CONTENT_READVERTISE_S
#define IOTDATA_NODE_CONTENT_READVERTISE_S (12u * 60u * 60u)
#endif

/* THE FLOOR UNDER RE-ORIGINATION, and the reason is not airtime. THE GENERATION IS FOUR BITS, so
   sixteen originations exhaust it and the seventeenth reuses a value that may still be in a relay's
   dedup memory -- after which the offer is suppressed, and the one message whose whole job is to
   keep arriving stops arriving. The safe interval is therefore long against the DEDUP LIFETIME
   rather than long in itself: a week-long broadcast lifetime divided by sixteen is about ten hours,
   which is why §3 describes the real cadence as "a few frames a week".
 *
 * THIS IS NOT THAT CADENCE. It is the floor that stops a runaway -- a script in a loop, a stuck
   retry -- burning the generation in under a minute and flooding the air doing it. Choosing the
   cadence is the advertiser's policy; refusing an absurd one is this module's. A bench defines it
   lower, which is what the gitignored host config is for. */
#ifndef IOTDATA_NODE_CONTENT_READVERTISE_MIN_S
#define IOTDATA_NODE_CONTENT_READVERTISE_MIN_S 60u
#endif

/* HOW MANY TIMES THE CADENCE WILL SAY ONE OFFER BEFORE IT STOPS, and this is a different kind of
 * limit from the two above. Those are about the ADVERTISER's airtime -- how often it may re-state
 * an offer, and how fast is too fast. This one is about THE AUDIENCE's battery.
 *
 * SEEN ON THE BENCH, 2026-11-25: a duty-cycled sensor is handed the same MANIFEST in window after
 * window, for hours and then days. Nothing is wrong with any single one of them -- the offer stands,
 * the floor is honoured, the window is open -- but the twentieth statement of an offer that a node
 * has already decided about is a wake, a decode and an offers-table apply that changes nothing, paid
 * for out of a battery. An offer that nobody has taken in four days is not going to be taken by
 * being said again in the same words.
 *
 * NOTHING IS LOST BY STOPPING, which is what makes a cap safe rather than a risk: `content-advertise`
 * re-states it on demand, and describing it again (author) is a new statement of a new thing. Both
 * reset the count -- see iotdata_node_content_manifest_retell().
 *
 * AND A SLEEPY NODE IS NOT CUT OFF BY IT, because origination is not what reaches one: a node
 * publishes a RECEIVE when it wakes and the holder hands it a frame it has been HOLDING, for
 * TTL_BCAST (a week) after that frame was originated. So what this bounds is how long a fresh frame
 * keeps being put in front of the fleet -- the discoverability horizon is the last origination plus
 * that week -- and what it trades is AIRTIME, not somebody's battery. The battery is bounded per
 * station at delivery instead (NOTES_CONTENT §16.2), which is where the per-station dimension is.
 *
 * 0 MEANS FOR EVER, which is the old behaviour and what a bench build wants when it is testing reach.
 *
 * THIS IS THE FLEET-WIDE HALF. An advertisement is a BROADCAST (§3) -- that is what an advertisement
 * IS, and it is how a node nobody knew was there hears one -- so a count kept here cannot be per
 * station: it stops the cadence for everybody at once. A PER-STATION cap is a second mechanism, at
 * DELIVERY rather than at origination, and it is specified in NOTES_CONTENT §16.2. */
#ifndef IOTDATA_NODE_CONTENT_READVERTISE_MAX
#define IOTDATA_NODE_CONTENT_READVERTISE_MAX 8u
#endif

/* THE LONGEST EXPIRY THIS NODE WILL HONOUR, applied to what ARRIVES and never to what we author.
   §3 makes 0xFFFF legitimate and likely common -- "an OTA should stay available until it is
   replaced" -- and names the consequence in the same breath: "an indefinite entry never ages out,
   so eviction is its only backstop". An advertiser that dies without revoking therefore holds a
   row on every node that ever heard it, for as long as that node runs.
 *
 * CLAMPING WHAT WE ACCEPT COSTS NOTHING, because §3 already requires periodic re-origination: a
   live offer is re-stated far inside any cap, so the clamp can only ever bite an advertiser that
   has gone quiet -- which is precisely the case it is for. The effect is that RE-ORIGINATION keeps
   an offer alive rather than the advertiser's say-so, and for a statement we cannot verify that is
   the right way round.
 *
 * NOT APPLIED TO OUR OWN. What we author is what we put on the wire, and `indefinite` is a value
   the protocol has; taking it away here would be this node protecting itself from itself. A
   receiver clamps it, which is where the judgement belongs. */
#ifndef IOTDATA_NODE_CONTENT_EXPIRY_MAX_M
#define IOTDATA_NODE_CONTENT_EXPIRY_MAX_M (7u * 24u * 60u) /* a week */
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE OFFERS POLICY -- the caps and what to do when they bite
//
// WHAT CHANGED AND WHY (2026-12-11). These were build constants, and one of them -- the per-origin
// share -- was a HALF of the table, which on the default eight rows is four. That is the right
// shape against the threat it was written for (one chatty or broken node must not lock the gateway
// out) and the wrong number for the topology this fleet actually has: in a star where the GATEWAY
// is the only holder anybody hears from, half the table is reserved for origins that will never
// use it, and a node can be told about four of its gateway's objects at a time. It cost a bench
// run: a suite using exactly four offers from the gateway could never be given a fifth, and the
// refusal was correct.
//
// SO THEY ARE A POLICY NOW, carried in the table, defaulted from the constants below and settable
// by the application from CONFIG. The module still includes nothing -- the caller passes values in,
// exactly as it passes `persistent` and `station` -- which is what keeps this testable on a host
// with no config framework, and what lets a unit test exercise a configuration rather than a build.
//
// THE SHARE IS A PERCENTAGE OF THE CONFIGURED MAX, not of the table. Two reasons: an operator who
// narrows the total expects the share to narrow with it, and a percentage is the only form in which
// one default is right for a two-row node and a sixteen-row one.
// -----------------------------------------------------------------------------------------------------------------------------------------

/* HOW MANY ROWS THIS NODE WILL FILL, of the MANIFESTS_MAX it was dimensioned for. Lower is a real
   thing to want -- a node that should only ever be told about one or two objects -- and the table
   is the cheap part, so this bounds the POLICY rather than the memory.
 *
 * ZERO MEANS HOLD NONE, AND NOT "THE WHOLE TABLE". That is the one decision in here worth arguing
 * about, because the other convention is used three times in this file (0 turns off the cadence,
 * the floor, the count). The difference is what a MISTAKE costs: if 0 meant "the maximum", an
 * operator who typed 0 intending "accept nothing" would get the widest setting there is, silently,
 * on the node they were trying to restrict. Wrong in the permissive direction is the expensive
 * direction -- the same shape as a scope parser answering an unknown word with the default three
 * groups, WIDER than asked (I.26). Refusing every offer is a legible state; quietly accepting
 * eight is not. */
#ifndef IOTDATA_NODE_CONTENT_OFFERS_MAX
#define IOTDATA_NODE_CONTENT_OFFERS_MAX IOTDATA_NODE_CONTENT_MANIFESTS_MAX
#endif

/* ONE ORIGINATING STATION'S SHARE, as a percentage of the configured max. §4's allocation puts the
   originating station in the top twelve bits of a content id, so this costs nothing to work out --
   and without it one chatty or broken node mints ids until the table is full and a legitimate offer
   from the gateway cannot get in at all. Our OWN rows are exempt: the table is ours, and a node is
   not its own attacker.
 *
 * MONOTONE, WITH NO MAGIC VALUE: 100 lets one origin fill the table, 0 refuses every foreign offer,
 * and everything between is a share. The old constant used 0 for "no limit", which is a value that
 * reads as the most restrictive setting and means the least restrictive one -- impossible to get
 * right from the name alone. Nothing in a config file carries this row yet, so the convention is
 * free to be the clearer one.
 *
 * SEVENTY-FIVE, AND THE NUMBER IS DERIVED RATHER THAN ROUND. On the default eight rows it is six,
 * which leaves exactly TWO for everybody else -- and two is §3's own floor: one advertiser offering
 * SEVERAL FLAVOURS of the same thing (a whole image and a patch against it, each its own
 * content-id) needs two rows for the endpoint to have the choice at all. So the default gives one
 * holder as much as it can while still leaving a second advertiser the minimum it needs to say one
 * complete thing. */
#ifndef IOTDATA_NODE_CONTENT_OFFERS_ORIGIN_PCT
#define IOTDATA_NODE_CONTENT_OFFERS_ORIGIN_PCT 75u
#endif

/* AND THE SHARE IS NEVER LESS THAN TWO, for the §3 reason above -- a share below two would stop a
   node holding both halves of one offer and the choice would never be available. Applied after the
   percentage, so a small table or a small percentage cannot round the choice away. NOT applied when
   the percentage is 0, which is the deliberate "refuse every foreign offer" setting: a floor that
   overrode that would make the restrictive end of the range unreachable. */
#ifndef IOTDATA_NODE_CONTENT_OFFERS_ORIGIN_MIN
#define IOTDATA_NODE_CONTENT_OFFERS_ORIGIN_MIN 2u
#endif

/* FORGET A HEARD OFFER OLDER THAN THIS, in minutes, WHATEVER IT CLAIMED. 0 is off, which is the
   behaviour this file had.
 *
 * IT IS NOT THE SAME THING AS IOTDATA_NODE_CONTENT_EXPIRY_MAX_M, which clamps an arriving expiry at
 * RECEIPT and is a build constant. That one decides what we are willing to WRITE DOWN; this one is
 * an operator's broom, applied on every look, so shortening it takes effect on rows already held
 * instead of only on the next thing to arrive. Both exist because they answer different questions:
 * "how long an expiry will I honour from a stranger" and "how stale is the oldest thing I am
 * prepared to still be holding".
 *
 * HEARD OFFERS ONLY. What we author is what we put on the wire, and an indefinite offer of our own
 * is a value the protocol has; sweeping it away here would be this node protecting itself from
 * itself -- the same reasoning, and the same exemption, as the receipt clamp. */
#ifndef IOTDATA_NODE_CONTENT_OFFERS_EXPIRE_M
#define IOTDATA_NODE_CONTENT_OFFERS_EXPIRE_M 0u
#endif

/* WHAT TO DO WHEN A CAP BITES: a victim RULE in the low nibble, modifiers above it.
 *
 * THE RULE IS AN ENUM AND NOT INDEPENDENT BITS, which is the whole reason the field is laid out
 * this way. OLDEST and NEWEST are mutually exclusive choices of victim, so as two bits they admit
 * 0x3 -- a value that cannot be obeyed and would have to be given an invented meaning. Four bits of
 * enum plus modifier flags above is the same shape as the VARIANT key ([flavour:3][variant:4]) and
 * leaves thirteen rules and ten modifiers spare.
 *
 * AN UNRECOGNISED RULE READS AS REFUSE. A config value is operator input and the conservative
 * answer to "I do not know what you asked for" is to keep what we have -- never to evict by a rule
 * we guessed at.
 *
 * WHAT REPLACED "NO EVICTION POLICY, DELIBERATELY" (the comment that used to sit at the refusal
 * below). It said §9 gives the module the choice by least-recent DEMAND, that demand is a signal
 * the requester supplies, that nothing supplied one, and that inventing an order would be inventing
 * the wrong one. That was right, and it is still right: neither rule here is demand. What changed is
 * that doing NOTHING turned out to have its own cost -- a table that fills with offers nobody has
 * restated and then refuses the one that matters -- and that re-origination gives us a signal that
 * is not demand but is not nothing either. §3 REQUIRES an advertiser to re-state a live offer, so
 * `stated_ms` is "when somebody last took the trouble to say this is still true". OLDEST evicts
 * what nobody has restated, which is self-maintaining and needs no new signal. Demand-ordering
 * remains the better rule and remains unbuilt; this is a rule we can defend, not the ideal one. */
#define IOTDATA_NODE_CONTENT_FULL_RULE_MASK       0x000Fu
#define IOTDATA_NODE_CONTENT_FULL_REFUSE          0x0000u /* keep what we have; refuse the arrival */
#define IOTDATA_NODE_CONTENT_FULL_OLDEST          0x0001u /* victim = least recently stated */
#define IOTDATA_NODE_CONTENT_FULL_NEWEST          0x0002u /* victim = most recently stated: stability over freshness */
/* NEVER CHOOSE A ROW A CONSUMER OWNS. The expensive thing on a node is a firmware bundle it has
   already spent hours of airtime fetching, and ownership is how the store says a consumer has
   claimed one.
 *
 * IT IS NOT THE SAME AS PROTECTING AN OTA *OFFER*, AND THAT IS BY DESIGN AND NOT A GAP. A MANIFEST
 * deliberately does not state what an object is FOR: the moment a kind field exists on the wire
 * there are too many kinds for one enum to hold, and every application that ever wants a new one
 * needs a protocol revision to get it. So what an object IS, and how much it matters, is left to
 * the APPLICATION to read off the manifest's NAME -- which is the field it already carries, costs
 * nothing to extend, and needs nobody's agreement. (Matt, 2026-12-11, confirming the original
 * decision. An earlier version of this comment called it a protocol gap; it is not one.)
 *
 * WHICH MEANS A KIND-AWARE PROTECTION BELONGS ABOVE THIS MODULE, not beside these bits. This file
 * cannot know what a name means and must not start guessing: if an application wants its firmware
 * offers preferred, the shape is a predicate IT supplies -- it reads the name, it knows its own
 * conventions -- and the policy consults it. Deliberately not built yet (see I.39). */
#define IOTDATA_NODE_CONTENT_FULL_PROTECT_CLAIMED 0x0010u
/* NEVER CHOOSE A ROW WE HOLD BYTES FOR. The store tolerates bytes nothing describes -- a file put
   there by cable is exactly that -- but throwing away the manifest for bytes we fetched loses the
   size and hash they were fetched AGAINST, so nothing can verify them afterwards. */
#define IOTDATA_NODE_CONTENT_FULL_PROTECT_HELD    0x0020u
/* BOTH PROTECTIONS ARE PREFERENCES AND NOT VETOES: if every candidate is protected the rule falls
   back to choosing among them, because the alternative is a table that can never make room again
   and a node that quietly stops hearing about anything new. A protection that can deadlock the
   mechanism it guards is worse than no protection. */

#ifndef IOTDATA_NODE_CONTENT_OFFERS_FULL
#define IOTDATA_NODE_CONTENT_OFFERS_FULL (IOTDATA_NODE_CONTENT_FULL_OLDEST | IOTDATA_NODE_CONTENT_FULL_PROTECT_CLAIMED | IOTDATA_NODE_CONTENT_FULL_PROTECT_HELD)
#endif

/* THE RULE AS THE TWO CALLERS ASK FOR IT.
 *
 * ADMISSION asks the policy and takes REFUSE for an answer: "may I give up a row to let this new
 * offer in" is a question an operator is entitled to say no to.
 *
 * A TRIM IS NOT ADMISSION AND REFUSE IS NOT AN ANSWER TO IT. If the configured total is three and
 * the table holds eight, nothing is being let in -- the node is holding more than it was told to.
 * Refusing to trim would mean a narrowed cap that takes effect only on offers that have not arrived
 * yet, which is not a cap; a node restricted to three rows would sit on eight indefinitely and the
 * operator's instruction would read as having done nothing. So a trim always has an order, and
 * where the policy gives none it is OLDEST -- the same least-recently-restated signal eviction uses,
 * and the only one this module has a defensible claim to. */
#define _IOTDATA_NODE_CONTENT_FULL_RULE(full)      ((uint16_t)((full) & (uint16_t)IOTDATA_NODE_CONTENT_FULL_RULE_MASK))
#define _IOTDATA_NODE_CONTENT_FULL_TRIM_RULE(full) ((_IOTDATA_NODE_CONTENT_FULL_RULE(full) == (uint16_t)IOTDATA_NODE_CONTENT_FULL_NEWEST) ? (uint16_t)IOTDATA_NODE_CONTENT_FULL_NEWEST : (uint16_t)IOTDATA_NODE_CONTENT_FULL_OLDEST)

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE DUPLICATE RULE -- SEVERAL PACKINGS OF ONE FILE, AND WHICH OF THEM THIS NODE KEEPS
//
// §3 makes `encoding` ONE type and ONE compression per manifest, so an advertiser offering the same
// object as xz AND gzip is offering TWO content-ids -- two manifests, two signature streams, two of
// everything on the air, because over the air the bytes genuinely are wholly different things. That
// is the right answer on the wire, and it arrives here looking like a sizing problem: an endpoint
// told about one object in five packings spends five rows on one file, against a per-origin share
// that is six of eight.
//
// IT IS NOT A SIZING PROBLEM. It is a CHOICE that nothing was making. There should only ever be one
// offer for one file; several may well arrive, and the endpoint keeps the one it would rather
// FETCH and discards the rest. The file is the NAME -- the field §3 already carries and the one an
// application already reads to decide what an object is -- and the packings are the ids.
// (Matt, 2026-12-11, settling what the encoding rule implies for the offers table.)
//
// SO THE KEY IS (ORIGINATING STATION, NAME) AND NEVER THE NAME ALONE. §4 puts the originator in the
// top twelve bits of the id, so it costs nothing to read, and two stations that each offer a
// "firmware.bin" are offering two different files -- one of which may be §8's advertiser of
// garbage. A rule keyed on the name alone would let anybody displace the gateway's offer by
// guessing what it is called, which is the same door "nothing off the air may touch an offer of
// ours" was closed against.
//
// A RELAY MUST NOT HAVE THIS TURNED ON, which is why the default is KEEP_ALL and why this is a row.
// A relay's whole job is to hold descriptions it cannot itself use -- see the `encoding` note in
// apply() -- so an intermediary that discarded four of five packings would be deciding, on behalf
// of every sensor behind it, which one they are allowed to have. The node that gets to choose is
// the one that PAYS for the choice: the endpoint spending the airtime. That is the same split §7
// makes for the signature stream -- mandatory to provide, optional to use.
// -----------------------------------------------------------------------------------------------------------------------------------------

#define IOTDATA_NODE_CONTENT_DUP_RULE_MASK         0x000Fu
#define IOTDATA_NODE_CONTENT_DUP_KEEP_ALL          0x0000u /* hold every packing and choose at fetch: a relay, and the old behaviour */
#define IOTDATA_NODE_CONTENT_DUP_SMALLEST          0x0001u /* the fewest bytes on the air */
#define IOTDATA_NODE_CONTENT_DUP_LARGEST           0x0002u /* the fewest bytes to UNPACK: a plain image needs no inflate, no scratch and no second buffer */
#define IOTDATA_NODE_CONTENT_DUP_FIRST             0x0003u /* whichever we heard first: no churn, and the same answer every time */
#define IOTDATA_NODE_CONTENT_DUP_LAST              0x0004u /* whichever we heard last: the advertiser's latest word wins */

/* AN UNRECOGNISED RULE READS AS KEEP_ALL, WHICH IS THE OPPOSITE OF WHAT THE FULL POLICY DOES WITH
   ONE -- and the two are worth telling apart, because they look like the same question asked twice.
   For FULL the only destructive outcome is EVICTING, so the conservative answer to "I do not know
   what you asked for" is REFUSE: keep what we have. HERE BOTH OUTCOMES DESTROY SOMETHING -- either
   a row we are holding or an offer somebody just made us -- so the conservative answer is the one
   that destroys neither, which is the feature being off. Conservative means "change nothing", and
   only sometimes does that mean "say no to the newcomer".

   A FUNCTION AND NOT A MASK, so adding a rule later cannot accidentally make a reserved value
   legal: every known rule is named here, and anything else is off. */
static inline uint16_t _iotdata_node_content_dup_rule(const uint16_t dup) {
    switch ((uint16_t)(dup & (uint16_t)IOTDATA_NODE_CONTENT_DUP_RULE_MASK)) {
    case (uint16_t)IOTDATA_NODE_CONTENT_DUP_SMALLEST:
    case (uint16_t)IOTDATA_NODE_CONTENT_DUP_LARGEST:
    case (uint16_t)IOTDATA_NODE_CONTENT_DUP_FIRST:
    case (uint16_t)IOTDATA_NODE_CONTENT_DUP_LAST:
        return (uint16_t)(dup & (uint16_t)IOTDATA_NODE_CONTENT_DUP_RULE_MASK);
    default:
        return (uint16_t)IOTDATA_NODE_CONTENT_DUP_KEEP_ALL;
    }
}

#ifndef IOTDATA_NODE_CONTENT_OFFERS_DUP
#define IOTDATA_NODE_CONTENT_OFFERS_DUP IOTDATA_NODE_CONTENT_DUP_KEEP_ALL
#endif

/* THE POLICY ITSELF, which an application fills from CONFIG and hands over. Held by value in the
   table so that reading it costs nothing on the path that matters -- every arriving manifest. */
typedef struct {
    uint8_t offers_max; /* rows this node will fill; 0 = hold none */
    uint8_t origin_pct; /* one station's share of that, 0..100 */
    uint16_t expire_m;  /* forget a heard offer older than this; 0 = off */
    uint16_t full;      /* the rule and its modifiers */
    uint16_t dup;       /* which packing of one file to keep; 0 = keep every one */
} iotdata_node_content_offers_policy_t;

/* Long enough for every field a describe() states, with the name at its full width. */
#define IOTDATA_NODE_CONTENT_MANIFEST_STR_MAX (96 + IOTDATA_NODE_CONTENT_NAME_MAX)

/* THE DUPLICATE THAT CANNOT SILENTLY DIVERGE. The chunk size is stated twice on purpose: the
   library states it because the protocol owns it, and d_module_filestore.h states it because a d_
   module has to be includable without the library. Neither can include the other, so this -- the
   one place that sees both -- is where they are made to agree. */
_Static_assert((uint32_t)D_FILESTORE_CHUNK_BYTES == (uint32_t)IOTDATA_CONTENT_CHUNK_BYTES, "the store's chunk size and the protocol's have drifted apart");

// -----------------------------------------------------------------------------------------------------------------------------------------

typedef struct {
    uint32_t id; /* 0 is not a content-id, so it marks an empty row */
    uint32_t size;
    uint64_t hash;
    uint32_t sig_id;
    uint16_t expiry_m;  /* AS STATED, from receipt. 0xFFFF indefinite; 0 never reaches a row */
    uint8_t generation; /* the header's tag, four bits, wrapping */
    uint8_t encoding;
    uint32_t stated_ms; /* our own clock when we heard it, or authored it */
    bool local;         /* authored here: only these may be advertised */
    /* WHEN WE LAST PUT IT ON THE AIR, which is not stated_ms: authoring restamps that, and an
       operator who describes an offer and advertises it in the same breath must not be told to
       wait. 0 is "never originated", so the first advertisement after an author -- or after a
       restart, where the row came back from a sidecar -- is always allowed. */
    uint32_t advertised_ms;
    /* HOW MANY TIMES THE CADENCE HAS SAID IT since anybody asked for it to be said -- against
       IOTDATA_NODE_CONTENT_READVERTISE_MAX, which is the audience's battery rather than our
       airtime. NOT THE GENERATION: that one is on the wire, is four bits, and wraps.
       VOLATILE, and deliberately not in the sidecar -- which is the same MANIFEST value that goes
       on the air and has nowhere to put it -- because a restart is a legitimate reason to say
       things again: the fleet may have changed while this node was down, and a node that came back
       up silent about everything it holds would be worse than one that repeats itself once. */
    uint8_t told;
    /* THE AGE OF A STORED OFFER, which is why there are two clocks here and not one.
     *
     * `stated_ms` above is the platform tick, and it is the right clock for everything this module
     * does WHILE RUNNING: expiry sweeps, re-advertise floors, listings. It is the wrong clock for
     * anything that has to survive going down, because hw_time_ms() reads esp_timer and RESTARTS AT
     * ZERO on every wake -- so a stored tick says nothing about how old an offer is, and comparing
     * one to a fresh tick reads as an offer stated in the far future.
     *
     * THIS is the same instant on the node's CONTINUOUS clock (iotdata_node_schedule_clock_ms):
     * RTC-held, monotonic, and fed the deep-sleep span, so a difference taken across a sleep is a
     * real number of milliseconds. It exists ONLY so a persisted row can say how old it is.
     *
     * A STAMP, NOT AN AGE, deliberately. An age would have to be recomputed to stay true, and the
     * image is packed when the table CHANGES -- so a table nobody touched would be restored with
     * the age it had when it was last written, for ever, and an offer in a quiet node would never
     * grow old. A stamp needs no refreshing: the age is taken at the moment it is read.
     *
     * ZERO MEANS UNSTAMPED, and is honest: a build whose owner never feeds the clock in gets rows
     * with no stamp, and the restore treats those as age-unknown rather than as age-zero. */
    uint32_t stated_clock_ms;
    uint32_t advertised_clock_ms; /* the same, for the re-origination floor */
    char name[IOTDATA_NODE_CONTENT_NAME_MAX + 1];
} iotdata_node_content_manifest_t;

/* THE CADENCE CANNOT BE FASTER THAN THE FLOOR, or every automatic refresh would be refused and the
   offer would silently stop being advertised -- the exact failure both numbers exist to prevent.
   Zero means off at either end and is excluded from the comparison. */
#if IOTDATA_NODE_CONTENT_READVERTISE_S > 0u && IOTDATA_NODE_CONTENT_READVERTISE_MIN_S > 0u
_Static_assert((unsigned)IOTDATA_NODE_CONTENT_READVERTISE_S >= (unsigned)IOTDATA_NODE_CONTENT_READVERTISE_MIN_S, "the re-advertise cadence is faster than the floor that refuses it");
#endif

typedef struct {
    iotdata_node_content_manifest_t m[IOTDATA_NODE_CONTENT_MANIFESTS_MAX];
    /* Whether THIS node's store survives a power cycle, which only the application knows: a
       directory may be a tmpfs, a SPIFFS partition is durable, and the harness's RAM store is not.
       It is here rather than in the seam because it is the one thing the STATUS summary needs that
       no backend call can answer, and widening d_filestore_t for one bool would touch four stores. */
    bool persistent;
    uint32_t stat_authored, stat_heard, stat_refreshed, stat_superseded, stat_revoked, stat_expired, stat_advertised;
    /* WHAT THE CAPS DID, counted rather than logged: a run of these is a neighbour behaving badly
       or an advertiser in a loop, and that is a thing to be able to read off a node. */
    uint32_t stat_capped;       /* an arriving expiry clamped to what this node will honour */
    uint32_t stat_crowded;      /* refused: that originator already has its share of the table */
    uint32_t stat_evicted;      /* a row given up to make room, by the full policy's rule */
    uint32_t stat_busy;         /* refused: the bytes it contradicts are in use, so the description cannot be made true */
    uint32_t stat_disowned;     /* an offer of ours dropped because this node was re-stationed out from under it */
    uint32_t stat_redundant;    /* refused: another packing of a file we already describe, and not the packing we want */
    uint32_t stat_contradicted; /* refused: a re-statement that disagreed about the bytes it was re-stating */
    uint32_t stat_forgotten;    /* an offer an operator dropped by hand, bytes kept */
    uint32_t stat_displaced;    /* a row given up for a better packing of the same file -- the only one of these that destroys no bytes */
    uint32_t stat_swept;        /* a heard offer forgotten for age alone, whatever it claimed */
    uint32_t stat_tooSoon;      /* an origination refused for coming round again too fast */
    uint32_t stat_stale;        /* an offer dropped because the bytes under it had been replaced */
    uint32_t stat_foreign;      /* an id claimed by the wrong station -- either way round */
    uint32_t stat_toldEnough;   /* an offer the cadence has stopped saying: it reached the cap */
    uint16_t station;           /* who we are, for §4's allocation; 0 = not told, checks off */
    /* THE CONTINUOUS CLOCK AS LAST SHOWN TO THIS TABLE, so the row-stamping sites do not each need
       a second argument threaded down to them -- see iotdata_node_content_manifests_clock(). An
       owner that never calls it leaves this at zero and every row goes unstamped, which the
       restore reads as age-unknown. */
    uint32_t clock_ms;
    bool clock_known;
    /* Both mean the node is misdimensioned or is being told nonsense, rather than that something
       went wrong, so they are counted and visible instead of logged once and lost. */
    uint32_t stat_full, stat_refused;
    /* THE CAPS AND WHAT TO DO WHEN THEY BITE. Build defaults at init, replaced by the application
       from CONFIG -- see iotdata_node_content_manifests_policy_set. By value because every arriving
       manifest reads it. */
    iotdata_node_content_offers_policy_t policy;
} iotdata_node_content_manifests_t;

// -----------------------------------------------------------------------------------------------------------------------------------------

/*
 * THE STATION IS WHO WE ARE ALLOWED TO BE, and §4 already decided it: a content id is
 * `(station << 12) | counter`, so the top twelve bits name the ORIGINATING station and nothing
 * else in the system may put them there. The architecture uses that shape everywhere; this is the
 * offers table holding up its end of it, in both directions:
 *
 *   WE MAY NOT AUTHOR an id that is not ours -- see author(). Without that, a node could describe
 *   content under somebody else's station, and would then refuse that station's own updates and
 *   revocations for it while going on serving the bytes. Immovable, and exactly the kind of thing
 *   that only shows up months later.
 *
 *   NOBODY ELSE MAY ADVERTISE one of ours -- see apply(). This is the rule that matters, because it
 *   does not depend on what is in the table: our own advertisement floods and comes back off every
 *   relay that heard it, and a down frame names its TARGET and carries no sender, so a manifest for
 *   our id arriving off the air is indistinguishable from the echo of one we sent. Taking it would
 *   hand our own generation and clock back to us from one hop away, mark the row not-ours, and
 *   since only a local row is ever originated, we would stop advertising our own content for good.
 *
 * 0 MEANS WE HAVE NOT BEEN TOLD, and then neither check is enforced -- a host harness, or a node
 * whose station is not settled when the store is mounted. The weaker table-state guard in apply()
 * still stands in that case, which is why it is kept rather than replaced.
 */
static inline void iotdata_node_content_manifests_init(iotdata_node_content_manifests_t *const t, const bool store_is_persistent, const uint16_t station) {
    if (t != NULL) {
        *t = (iotdata_node_content_manifests_t){ 0 };
        t->persistent = store_is_persistent;
        t->station = station;
        /* THE BUILD DEFAULTS, so a node that never mentions config behaves exactly as the constants
           say -- and so a host unit test gets a sane policy without wiring one. An application that
           has config calls policy_set() afterwards. */
        t->policy = (iotdata_node_content_offers_policy_t){
            .offers_max = (uint8_t)IOTDATA_NODE_CONTENT_OFFERS_MAX,
            .origin_pct = (uint8_t)IOTDATA_NODE_CONTENT_OFFERS_ORIGIN_PCT,
            .expire_m = (uint16_t)IOTDATA_NODE_CONTENT_OFFERS_EXPIRE_M,
            .full = (uint16_t)IOTDATA_NODE_CONTENT_OFFERS_FULL,
            .dup = (uint16_t)IOTDATA_NODE_CONTENT_OFFERS_DUP,
        };
    }
}

/* REPLACE THE POLICY, clamped to what this build can actually honour. Called by an application
   from CONFIG -- at startup, and again from the config NOTIFY hook so a change bites without a
   reboot, which is the whole point of these being rows rather than constants.
 *
 * CLAMPED HERE AND NOT TRUSTED FROM THE CALLER, because a config row's bounds are checked against
 * the row's own MIN/MAX and nothing there knows IOTDATA_NODE_CONTENT_MANIFESTS_MAX: a value of 12
 * on an eight-row build is a legal row and an impossible policy. Clamping at the seam means the
 * rest of this file can treat the policy as true. */
/* FEED THE CONTINUOUS CLOCK IN. Called by the owner beside its tick, which is the only place that
 * has a node to read it from -- this module deliberately knows nothing about iotdata_node_t.
 *
 * A SEPARATE CALL AND NOT A TICK ARGUMENT, because the tick is not the only entry point that
 * stamps a row: a manifest arriving off the air stamps one, and so does an origination, and both
 * can happen between two ticks. Holding the value on the table means every one of those sites gets
 * the right clock without a second parameter threaded through the module's whole surface.
 *
 * AN OWNER THAT NEVER CALLS THIS still works exactly as before: rows go unstamped, nothing is
 * mis-dated, and a restore simply cannot say how old they are. That is the honest degradation --
 * a host unit test and a build with no schedule both land there. */
static inline void iotdata_node_content_manifests_clock(iotdata_node_content_manifests_t *const t, const uint32_t clock_ms) {
    if (t != NULL) {
        t->clock_ms = clock_ms;
        t->clock_known = true;
    }
}

static inline void iotdata_node_content_manifests_policy_set(iotdata_node_content_manifests_t *const t, const iotdata_node_content_offers_policy_t *const p) {
    if (t == NULL || p == NULL)
        return;
    t->policy = *p;
    if (t->policy.offers_max > (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX)
        t->policy.offers_max = (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX;
    if (t->policy.origin_pct > 100u)
        t->policy.origin_pct = 100u;
    /* `full` AND `dup` NEED NO CLAMP, which is what the enum-in-a-nibble shape buys: an unknown
       rule is resolved to a defined answer at every point of use (REFUSE for one, KEEP_ALL for the
       other) rather than being corrected here into a rule the operator did not ask for. */
}

/* HOW MANY ROWS WE WILL FILL. A question rather than a field for §9's reason -- the policy may
   change under us, and a mirrored copy would be a second thing to keep in step. */
static inline uint8_t iotdata_node_content_offers_max(const iotdata_node_content_manifests_t *const t) {
    if (t == NULL)
        return 0u;
    return (t->policy.offers_max > (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX) ? (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX : t->policy.offers_max;
}

/* ONE FOREIGN STATION'S SHARE OF THAT, in rows.
 *
 * TRUNCATING AND NOT ROUNDING, because this is a CAP: 66% of eight is 5.28 rows and the honest
 * reading of a cap is five. Rounding up would make a share slightly larger than the operator asked
 * for, which is the permissive direction and the one worth avoiding.
 *
 * THEN FLOORED AT §3's TWO -- except at 0, which is the deliberate "refuse every foreign offer"
 * setting and must stay reachable. A floor that overrode it would make the restrictive end of the
 * range impossible to ask for, which is exactly the trap the old `0 means no limit` was. */
static inline uint8_t iotdata_node_content_offers_origin_max(const iotdata_node_content_manifests_t *const t) {
    if (t == NULL)
        return 0u;
    if (t->policy.origin_pct == 0u)
        return 0u;
    const uint8_t total = iotdata_node_content_offers_max(t);
    uint32_t share = ((uint32_t)total * (uint32_t)t->policy.origin_pct) / 100u;
    if (share < (uint32_t)IOTDATA_NODE_CONTENT_OFFERS_ORIGIN_MIN)
        share = (uint32_t)IOTDATA_NODE_CONTENT_OFFERS_ORIGIN_MIN;
    /* AND NEVER MORE THAN THE TOTAL, which the floor can otherwise breach on a table of one. */
    if (share > (uint32_t)total)
        share = (uint32_t)total;
    return (uint8_t)share;
}

/* True if this id belongs to the station we are. */
static inline bool _iotdata_node_content_manifest_is_ours(const iotdata_node_content_manifests_t *const t, const uint32_t id) {
    return t != NULL && t->station != 0u && (uint16_t)(id >> 12) == t->station;
}

static inline uint8_t iotdata_node_content_manifests_count(const iotdata_node_content_manifests_t *const t) {
    uint8_t n = 0;
    if (t != NULL)
        for (uint8_t i = 0; i < (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX; i++)
            if (t->m[i].id != 0u)
                n++;
    return n;
}

static inline const iotdata_node_content_manifest_t *iotdata_node_content_manifest_find(const iotdata_node_content_manifests_t *const t, const uint32_t id) {
    if (t != NULL && id != 0u)
        for (uint8_t i = 0; i < (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX; i++)
            if (t->m[i].id == id)
                return &t->m[i];
    return NULL;
}

/* Walk the occupied rows. *cursor starts at 0 and is the caller's; the row is handed out by
   pointer into the table, so it is valid until the next apply(). */
static inline bool iotdata_node_content_manifest_iterate(const iotdata_node_content_manifests_t *const t, uint8_t *const cursor, const iotdata_node_content_manifest_t **const out) {
    if (t != NULL && cursor != NULL && out != NULL)
        while (*cursor < (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX) {
            const iotdata_node_content_manifest_t *const m = &t->m[(*cursor)++];
            if (m->id != 0u) {
                *out = m;
                return true;
            }
        }
    return false;
}

/* What is LEFT of the offer, in minutes, which is the form §13's response reports. Indefinite stays
   indefinite rather than counting down from 45 days, because the two are different statements.
 *
 * IT ROUNDS UP, AND THAT IS NOT A ROUNDING PREFERENCE. 0 in this field is the REVOCATION sentinel,
   and §13 has a holder re-reporting its observed remainder in the same field an advertisement
   states one in -- so a row with fifty seconds left that answered 0 would be passing on "destroy
   your copy". Truncating the ELAPSED minutes is what keeps 0 meaning expired and nothing else; the
   cost is over-stating a live offer by under a minute, against a field that spans 45 days.
 *
 * The difference is read as SIGNED, which is the same idiom iotdata_node_down.h orders its own
   thresholds with, and here it is load-bearing rather than tidy: a stamp that is ahead of the
   clock being compared against it makes an unsigned subtraction 4.29 billion milliseconds, every
   expiry instantly past, and a 24-hour offer vanishes on the next tick. Threading the pass's clock
   (see iotdata_node_control_fn) is what should stop a stamp ever being ahead; this is what stops
   the consequence being catastrophic if one ever is -- and the gateway's own control chain does
   not thread one yet. A stamp in the future reads as "just stated", which is what it is.
 *
 * It survives one wrap of the millisecond clock and does not have to survive two, because the
   widest statable expiry (0xFFFE minutes, 45.5 days) is inside the 49.7 days the clock orders. An
   indefinite row never does the arithmetic at all. */
static inline uint16_t iotdata_node_content_manifest_remaining_m(const iotdata_node_content_manifest_t *const m, const uint32_t now_ms) {
    if (m == NULL)
        return 0u;
    if (m->expiry_m == (uint16_t)IOTDATA_CONTENT_EXPIRY_INDEFINITE)
        return (uint16_t)IOTDATA_CONTENT_EXPIRY_INDEFINITE;
    const int32_t since_ms = (int32_t)(now_ms - m->stated_ms);
    const uint32_t elapsed_m = (since_ms <= 0) ? 0u : ((uint32_t)since_ms / 60000u);
    return (elapsed_m >= (uint32_t)m->expiry_m) ? 0u : (uint16_t)((uint32_t)m->expiry_m - elapsed_m);
}

/* THE OFFER'S OWN REMAINING, NARROWED BY THE BROOM. Everything a human or a listing reads goes
 * through this; the pure function above stays pure and answers only what the offer CLAIMED.
 *
 * WHY TWO FUNCTIONS RATHER THAN ONE WITH A TABLE ARGUMENT. `remaining_m` is a question about a row
 * and is asked as one in a dozen places including every unit test; widening it would turn a pure
 * accessor into a policy call at each of them for the sake of a bound that applies to heard offers
 * only. Keeping both means the name says which question is being asked -- and the tick, the
 * description and the listing all ask this one, so the figure an operator sees is the effective one
 * and not a claim the broom is about to overrule.
 *
 * LOCAL ROWS ARE UNTOUCHED: see the policy constant for why what we author is ours to keep. */
static inline uint16_t iotdata_node_content_manifest_remaining_effective_m(const iotdata_node_content_manifests_t *const t, const iotdata_node_content_manifest_t *const m, const uint32_t now_ms) {
    const uint16_t own = iotdata_node_content_manifest_remaining_m(m, now_ms);
    if (t == NULL || m == NULL || m->local || t->policy.expire_m == 0u)
        return own;
    /* Signed, for remaining_m's reason: these are tick counts that wrap at 24.855 days and a clock
       that has not reached stated_ms yet must read as no age rather than as forty-nine days of it. */
    const int32_t since_ms = (int32_t)(now_ms - m->stated_ms);
    const uint32_t age_m = (since_ms <= 0) ? 0u : ((uint32_t)since_ms / 60000u);
    if (age_m >= (uint32_t)t->policy.expire_m)
        return 0u;
    const uint16_t left = (uint16_t)((uint32_t)t->policy.expire_m - age_m);
    /* INDEFINITE IS NOT A NUMBER, so it cannot be compared with one -- it is the sentinel 0xFFFF
       and would win every minimum. An indefinite offer under a broom has exactly the broom's
       remaining, which is the case the broom was added for. */
    if (own == (uint16_t)IOTDATA_CONTENT_EXPIRY_INDEFINITE)
        return left;
    return (left < own) ? left : own;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE ONE CODE PATH
// -----------------------------------------------------------------------------------------------------------------------------------------

/*
 * A NAME INTO A ROW, CLIPPED ON PURPOSE. §3 calls 32 bytes a recommendation and not a limit, so a
 * name arriving off the air or typed at a console can be longer than a row holds, and losing its
 * tail is a worse listing rather than a wrong offer -- the id, the size and the hash are what
 * anything acts on.
 *
 * WRITTEN AS A BOUNDED COPY AND NOT AS snprintf("%s"), because -Wformat-truncation is right to
 * object to the latter and cannot tell "deliberately clipped" from "oops": the aarch64 -O3 build
 * refused it the moment restore() started handing it a name out of a 96-byte sidecar buffer. The
 * intent belongs in the code rather than in a suppression.
 */
static inline void _iotdata_node_content_manifest_name(char *const dst, const char *const src) {
    size_t n = 0;
    if (src != NULL)
        while (src[n] != '\0' && n < (size_t)IOTDATA_NODE_CONTENT_NAME_MAX)
            n++;
    if (n > 0u)
        memcpy(dst, src, n);
    dst[n] = '\0';
}

/* CHOOSE A ROW TO GIVE UP, clear it, and hand it back -- or NULL, which means refuse the arrival.
 *
 * `origin` NARROWS IT TO ONE STATION'S ROWS, and that is not an optimisation: when the PER-ORIGIN
 * share is what bit, evicting somebody else's row makes no room at all under the share that
 * refused us, so the arrival would be refused a second time having destroyed an innocent row. The
 * total cap passes 0 and may take any evictable row.
 *
 * OUR OWN ROWS ARE NEVER CANDIDATES. The table is ours; a node is not its own attacker; and a local
 * row is something an operator typed. It is also why nothing here touches a sidecar: only local
 * rows have one (see the tick, which forgets a local row's sidecar and not a heard row's), so a
 * victim never has a file behind it.
 *
 * TWO PASSES, PROTECTIONS FIRST AS A PREFERENCE. Pass one ignores protected rows; pass two
 * considers everything. A protection that could leave no candidate would be a table that can never
 * make room again -- a node that quietly stops hearing about anything new, which is the failure the
 * whole policy exists to end.
 *
 * AGE AND NOT `stated_ms` ITSELF, for the 24.855-day reason: a tick count wraps, so "oldest" is the
 * largest `now - stated` as a signed difference and never the smallest absolute value. */
static inline iotdata_node_content_manifest_t *_iotdata_node_content_manifest_evict(iotdata_node_content_manifests_t *const t, iotdata_node_content_t *const c, const uint16_t origin, const uint16_t rule, const uint32_t now_ms) {
    if (t == NULL)
        return NULL;
    if (rule != (uint16_t)IOTDATA_NODE_CONTENT_FULL_OLDEST && rule != (uint16_t)IOTDATA_NODE_CONTENT_FULL_NEWEST)
        return NULL; /* REFUSE, and so is any rule this build does not know */

    for (uint8_t pass = 0; pass < 2u; pass++) {
        iotdata_node_content_manifest_t *best = NULL;
        int32_t best_age = 0;
        for (uint8_t i = 0; i < (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX; i++) {
            iotdata_node_content_manifest_t *const m = &t->m[i];
            if (m->id == 0u || m->local)
                continue;
            if (origin != 0u && (uint16_t)(m->id >> 12) != origin)
                continue;
            if (pass == 0u) {
                if ((t->policy.full & (uint16_t)IOTDATA_NODE_CONTENT_FULL_PROTECT_CLAIMED) != 0u && c != NULL && iotdata_node_content_owner(c, m->id) != NULL)
                    continue;
                if ((t->policy.full & (uint16_t)IOTDATA_NODE_CONTENT_FULL_PROTECT_HELD) != 0u && c != NULL) {
                    uint32_t total = 0u, held = 0u;
                    if (iotdata_node_content_stat(c, m->id, &total, &held) && held > 0u)
                        continue;
                }
            }
            const int32_t age = (int32_t)(now_ms - m->stated_ms);
            if (best == NULL || (rule == (uint16_t)IOTDATA_NODE_CONTENT_FULL_OLDEST ? (age > best_age) : (age < best_age))) {
                best = m;
                best_age = age;
            }
        }
        if (best != NULL) {
            *best = (iotdata_node_content_manifest_t){ 0 };
            t->stat_evicted++;
            return best;
        }
    }
    return NULL;
}

/* -----------------------------------------------------------------------------------------------
 * ONE FILE, SEVERAL PACKINGS. See THE DUPLICATE RULE above for what this is for and why the key is
 * the originating station and the name.
 * -------------------------------------------------------------------------------------------- */

/* TWO ROWS THAT ARE THE SAME FILE PACKED DIFFERENT WAYS: a different id, the same originator, the
 * same non-empty name, and neither of them ours.
 *
 * AN EMPTY NAME IS NEVER A MATCH. The name is optional on the wire and a row can legitimately hold
 * "", so without this two unnamed offers from one station would collapse into one -- an offer lost
 * on the strength of a field that neither of them stated. Nameless is "no opinion", not "the same
 * file as that other nameless thing".
 *
 * AND A LOCAL ROW IS NEVER A MATCH EITHER, IN EITHER DIRECTION -- the exemption the share, the
 * broom and the chooser all make. An ADVERTISER authoring one object five ways is doing it ON
 * PURPOSE: that is the mechanism this whole rule sits downstream of, and a gateway that
 * deduplicated its own table would publish one packing and keep the other four to itself.
 *
 * IT IS DEFENCE IN DEPTH AND NOT THE PROTECTION THAT ACTUALLY HOLDS, which is worth stating
 * because the first version of this comment claimed the opposite and a mutation proved it wrong:
 * removing this guard changed no behaviour any test could see. `author()` refuses to describe an
 * object this node is not holding IN FULL, so a local row ALWAYS has bytes behind it -- and the
 * invested veto below already spares every row that does. The guard is what keeps that true when
 * there is no store to ask: `c == NULL` is a supported state (a host harness; the chooser checks
 * for it too) and the veto silently answers "nothing invested" in it. So this is the only thing
 * standing between a storeless table and a collapsed advertiser.
 *
 * THE NAME IS COMPARED AS STORED, SO AT 32 CHARACTERS. Two files from one station whose first 32
 * characters agree read as one file here; the case to know about is a long shared prefix with the
 * distinguishing part at the END. That is the cost of a bounded row, it is the same cost the
 * listing already pays, and the answer is a shorter name rather than a wider table. */
static inline bool _iotdata_node_content_manifest_dup_same(const iotdata_node_content_manifest_t *const a, const iotdata_node_content_manifest_t *const b) {
    return a != NULL && b != NULL && a->id != 0u && b->id != 0u && a->id != b->id && !a->local && !b->local && (a->id >> 12) == (b->id >> 12) && a->name[0] != '\0' && strcmp(a->name, b->name) == 0;
}

/* WHICH OF THE TWO TO KEEP: true to keep `a` and drop `b`.
 *
 * `b_is_later` IS AN ARGUMENT RATHER THAN A COMPARISON OF `stated_ms`, because one of the two
 * callers is holding an ARRIVAL that has no `stated_ms` yet -- apply() stamps it after this
 * decision, so reading the field here would make every arriving manifest look infinitely old and
 * FIRST and LAST would both answer backwards.
 *
 * A TIE FALLS BACK TO THE ESTABLISHED ROW, and that is not a detail. Two packings of equal size
 * under SMALLEST is an ordinary case -- a tarball and a zipfile of the same payload land within
 * bytes of each other -- and a rule that churned the row on each re-statement would give a node
 * that never settles and a transfer that starts again every time the advertiser repeats itself. */
static inline bool _iotdata_node_content_manifest_dup_keep(const uint16_t rule, const iotdata_node_content_manifest_t *const a, const iotdata_node_content_manifest_t *const b, const bool b_is_later) {
    switch (rule) {
    case (uint16_t)IOTDATA_NODE_CONTENT_DUP_SMALLEST:
        return (a->size != b->size) ? (a->size < b->size) : b_is_later;
    case (uint16_t)IOTDATA_NODE_CONTENT_DUP_LARGEST:
        return (a->size != b->size) ? (a->size > b->size) : b_is_later;
    case (uint16_t)IOTDATA_NODE_CONTENT_DUP_LAST:
        return !b_is_later;
    case (uint16_t)IOTDATA_NODE_CONTENT_DUP_FIRST:
    default: /* unreachable: the caller resolves an unknown rule to KEEP_ALL and never gets here */
        return b_is_later;
    }
}

/* HAS THIS NODE ALREADY SPENT SOMETHING ON THIS ID -- bytes received, or a consumer that claimed it.
 *
 * A ROW WITH ANYTHING INVESTED IN IT IS NOT DISPLACED, AND THAT IS A VETO AND NOT A PREFERENCE.
 * The rule exists to SAVE airtime; giving up a row for an object this node has already spent
 * airtime fetching would spend more to save less, and if a consumer owns it then the bytes are in
 * use and this row is the size and hash that verify them.
 *
 * WHEN THE LOSER CANNOT BE DROPPED, BOTH ARE KEPT. The pair degrades to KEEP_ALL: the arrival goes
 * on to face the ordinary caps, where being refused for want of a row is counted as crowding and
 * not as redundancy. Refusing the arrival instead would have been one line shorter and loses the
 * information for good -- where keeping both leaves the choice available and lets a later TICK
 * collapse the pair, once whatever was invested in the loser has been finished with or deleted.
 *
 * AND UNLIKE THE FULL POLICY'S PROTECTIONS, WHICH ARE TWO-PASS PREFERENCES, this one cannot
 * deadlock what it guards: no room is being made here, so refusing to displace costs one row and
 * never the ability to admit anything ever again. That asymmetry is the whole reason one is a
 * preference and this is a veto.
 *
 * A CONSEQUENCE WORTH NAMING: a displaced row never has bytes behind it, so displacement is a pure
 * table operation and touches the store not at all. No delete to have refused, nothing orphaned,
 * and nothing for I.40's ordering rule to be careful about. */
static inline bool _iotdata_node_content_manifest_dup_invested(iotdata_node_content_t *const c, const uint32_t id) {
    uint32_t total = 0u, held = 0u;
    if (c == NULL)
        return false;
    if (iotdata_node_content_owner(c, id) != NULL)
        return true;
    return iotdata_node_content_stat(c, id, &total, &held) && held > 0u;
}

/* THE ARRIVAL AGAINST THE TABLE.
 *
 *    0   no duplicate, or the loser is spared by the veto: carry on as if the rule were off
 *   +1   `*victim` is a row of this same originator, given up for the arrival, cleared and ready
 *   -1   the arrival is the packing we would rather not have, and is not recorded at all
 *
 * IT RUNS BEFORE THE CAPS, which is I.40's ordering and matters here for I.40's reason: a redundant
 * arrival refused AFTER the cap block would have evicted an innocent row to make space for a
 * statement this module then threw away. Every refusal comes before anything is given up.
 *
 * AND A DISPLACEMENT MAKES ROOM EXACTLY WHERE THE ARRIVAL NEEDS IT, which is why neither cap has to
 * run afterwards: the freed row belonged to the same originator, so that station's share has one
 * more in it and the table's total has one more in it, by construction. */
static inline int _iotdata_node_content_manifest_dup(iotdata_node_content_manifests_t *const t, iotdata_node_content_t *const c, const iotdata_node_content_manifest_t *const in, iotdata_node_content_manifest_t **const victim) {
    if (t == NULL || in == NULL || victim == NULL)
        return 0;
    *victim = NULL;
    const uint16_t rule = _iotdata_node_content_dup_rule(t->policy.dup);
    if (rule == (uint16_t)IOTDATA_NODE_CONTENT_DUP_KEEP_ALL || in->local)
        return 0;
    for (uint8_t i = 0; i < (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX; i++) {
        iotdata_node_content_manifest_t *const m = &t->m[i];
        if (!_iotdata_node_content_manifest_dup_same(m, in))
            continue;
        /* `in` IS THE LATER OF THE TWO BY CONSTRUCTION: it is arriving now, and `m` is already here. */
        if (_iotdata_node_content_manifest_dup_keep(rule, m, in, true)) {
            t->stat_redundant++;
            return -1;
        }
        if (_iotdata_node_content_manifest_dup_invested(c, m->id))
            return 0;
        *victim = m;
        *m = (iotdata_node_content_manifest_t){ 0 };
        t->stat_displaced++;
        return 1;
    }
    return 0;
}

/* COLLAPSE PACKINGS THE TABLE IS ALREADY HOLDING, which is what makes this a POLICY rather than
 * merely an admission test -- the same argument the trim makes, and the same failure without it. A
 * rule that bit only on offers that have not arrived yet would read as having done nothing on the
 * node whose five rows the operator was looking at when they set it, and the five would sit there
 * until they aged out on their own.
 *
 * ONE PASS IS ENOUGH FOR ANY NUMBER OF PACKINGS OF ONE FILE, because a loser is cleared before the
 * next comparison is made and the comparison is a total order with ties broken by age: three rows
 * collapse to one in the same sweep, and a cleared row stops matching anything. A pair the veto
 * spares stays a pair, deliberately, and the next tick tries again. */
static inline int _iotdata_node_content_manifest_dup_reconcile(iotdata_node_content_manifests_t *const t, iotdata_node_content_t *const c, const uint32_t now_ms) {
    int gone = 0;
    const uint16_t rule = _iotdata_node_content_dup_rule(t->policy.dup);
    if (rule == (uint16_t)IOTDATA_NODE_CONTENT_DUP_KEEP_ALL)
        return 0;
    for (uint8_t i = 0; i < (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX; i++)
        for (uint8_t j = (uint8_t)(i + 1u); j < (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX; j++) {
            iotdata_node_content_manifest_t *const a = &t->m[i];
            iotdata_node_content_manifest_t *const b = &t->m[j];
            if (!_iotdata_node_content_manifest_dup_same(a, b))
                continue;
            /* WHICH OF THEM WE HEARD LAST, as a signed difference for the 24.855-day reason: the
               LARGER age is the older row, so `b` is the later one when its age is the smaller. */
            const bool b_is_later = (int32_t)(now_ms - b->stated_ms) < (int32_t)(now_ms - a->stated_ms);
            iotdata_node_content_manifest_t *const loser = _iotdata_node_content_manifest_dup_keep(rule, a, b, b_is_later) ? b : a;
            if (_iotdata_node_content_manifest_dup_invested(c, loser->id))
                continue;
            *loser = (iotdata_node_content_manifest_t){ 0 };
            t->stat_displaced++;
            gone++;
        }
    return gone;
}

static inline iotdata_node_content_manifest_t *_iotdata_node_content_manifest_slot(iotdata_node_content_manifests_t *const t, const uint32_t id) {
    for (uint8_t i = 0; i < (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX; i++)
        if (t->m[i].id == id)
            return &t->m[i];
    return NULL;
}

/*
 * Apply one manifest, however it reached us.
 *
 * WHAT IT CHECKS AGAINST THE STORE, and what it leaves to whoever reads the file. §3: "if an entry
 * arrives for an id a node holds bytes for, and its total size or gross hash differs, the held
 * bytes are destroyed" -- which is what makes id reuse safe, since the recommended allocation
 * wraps after 4096. The SIZE is asked of the store, which costs a stat. The HASH is compared only
 * against a manifest we already had, which is free; comparing it against the bytes would mean
 * reading the whole file, and iotdata_node_content_checksum() says plainly why a tick may not do
 * that. So an offer that agrees on size and arrives for bytes nothing has described before is
 * recorded and the bytes kept -- and the hash still has to hold, at the one moment the full read
 * belongs: when something verifies the file in order to use it.
 */
static inline iotdata_node_content_status_t _iotdata_node_content_manifest_apply(iotdata_node_content_manifests_t *const t, iotdata_node_content_t *const c, const iotdata_node_content_manifest_t *const in, const uint32_t now_ms) {
    if (t == NULL || in == NULL)
        return IOTDATA_NODE_CONTENT_ERR_STATE;
    if (!iotdata_node_content_id_is_valid(in->id)) {
        t->stat_refused++;
        return IOTDATA_NODE_CONTENT_ERR_ID;
    }

    iotdata_node_content_manifest_t *row = _iotdata_node_content_manifest_slot(t, in->id);
    /* SNAPSHOT BEFORE THE CAP BLOCK CAN MOVE `row`. The supersede check below asks whether the
       PREVIOUS description's hash disagrees with the arriving one, and by then `row` may point at a
       slot the cap block chose -- a freshly evicted one, or an empty one -- which is a different
       question with the same spelling. These two are the row as it was when we walked in. */
    const iotdata_node_content_manifest_t *const was_row = row;
    const uint64_t was_hash = (row != NULL) ? row->hash : 0u;

    /*
     * NOTHING OFF THE AIR MAY TOUCH AN OFFER OF OURS. This is first because everything below it
     * can reach the store: a revocation DELETES, and a manifest whose size or hash disagrees with
     * what we hold DELETES. The refusal used to sit after both of them, where it correctly kept
     * the row and had already lost the bytes.
     *
     * §8 IS WHAT MAKES THAT SERIOUS: there is no authenticity in a manifest, so "anyone can
     * advertise a content-id" also meant anyone could destroy the content behind one -- a single
     * 38-byte frame naming an id a gateway was distributing, and the image was gone from it. The
     * ordinary case is more mundane and just as wrong: our own advertisement coming back off a
     * relay carries our id, and a hash that has moved on since would have had us delete our own
     * bytes on hearing ourselves.
     *
     * AN OPERATOR STILL WITHDRAWS THEIR OWN CONTENT, through the local entry points -- revoke()
     * and the console and MQTT verbs that reach it, all of which arrive here with local set. What
     * is refused is a frame off the air deciding the fate of bytes this node stands behind.
     */
    if (!in->local && _iotdata_node_content_manifest_is_ours(t, in->id)) {
        /* §4'S RULE, AND IT DOES NOT CONSULT THE TABLE -- which is the point. The guard below can
           only speak for ids we currently have a row for, so an offer of ours that had expired, or
           been crowded out, left our own content reachable from the air again: a revocation naming
           it would have deleted the bytes. This holds whether or not we remember the offer. */
        t->stat_foreign++;
        return IOTDATA_NODE_CONTENT_ERR_STATION;
    }
    if (row != NULL && row->local && !in->local) {
        /* THE SAME RULE FROM TABLE STATE, for a node that has not been told its station. Weaker,
           because it needs the row to still be there, and kept for exactly that case. */
        t->stat_refused++;
        return IOTDATA_NODE_CONTENT_ERR_STATE;
    }

    /* -------------------------------------------------------------------------------------------
     * ONE MANIFEST PER CONTENT ID, AND A MANIFEST MAY SUPERSEDE ITSELF.
     *
     * The table gives the first half structurally: every write goes through `_slot(t, in->id)`, so
     * an id has one row or none and a second description of it REPLACES the first rather than
     * joining it. That is what makes the second half safe to allow -- and allowing it is what gives
     * an advertiser a way to CHANGE a live offer, the expiry included, without a second mechanism:
     * re-state it with a shorter one and it lapses; re-state it with 0 and it is revoked outright.
     * (Matt, 2026-12-11.)
     *
     * BUT WHAT MAY CHANGE IS WHAT THE OFFER SAYS, NOT WHAT THE BYTES ARE. Two of these fields are
     * facts about the object itself and one is a claim about how it is packed:
     *
     *     size, hash     what the bytes ARE. A disagreement is not a correction, it is a DIFFERENT
     *                    OBJECT under a recycled id -- §3's case, since the recommended allocation
     *                    wraps after 4096 -- and it is handled below by destroying what we hold.
     *                    Refusing it instead would be the worse bug: a node would sit on stale
     *                    bytes for ever and refuse every description of what actually replaced them.
     *
     *     encoding       HOW they are packed, and it is fixed by the bytes just as firmly, because
     *                    the hash is of the ON-AIR object. The same bytes cannot be both xz and
     *                    gzip, so a re-statement that keeps the size and the hash and changes the
     *                    encoding is a statement that CANNOT BE TRUE -- one of the two labels is
     *                    wrong, and nothing on the air can tell us which (§8). So it is refused,
     *                    and §3 already says what an advertiser with a second encoding should do:
     *                    use a second content id. This is the check the rule needed and did not have.
     *
     * AND THE REST IS THE ADVERTISER'S TO RESTATE: the expiry (clamped as ever), the name, the
     * generation, and the SIGNATURE STREAM ID -- that last one deliberately, and it is the only
     * judgement call here. The stream's CONTENTS are fixed by the content, but which id carries
     * them is an allocation choice, so an advertiser that republishes the stream elsewhere is
     * saying something true. A fetcher holding the old id still holds valid bytes either way.
     *
     * NOT APPLIED TO WHAT WE AUTHOR. The encoding is precisely the field `author()` exists to
     * supply -- "what no amount of reading the file would reveal" -- so an operator correcting a
     * mislabel on their own offer is the authority on it.
     *
     * AND `!in->local` IS NOT WHAT MAKES THAT TRUE, which is worth writing down because a mutation
     * removing it changed nothing any test could see. `author()` CLEARS a local slot before calling
     * this, so `was_row` is already NULL on the authoring path and the condition cannot be reached
     * there at all -- the operator's freedom to re-label comes from that clear, not from this term.
     * The term is kept as belt-and-braces: it is what would still hold if the clear ever went, and
     * one word is a cheap way to make an intention survive a refactor of somebody else's function.
     * (Same shape, and the same mutation finding, as the `local` guard in `_dup_same`.)
     * ---------------------------------------------------------------------------------------- */
    if (!in->local && was_row != NULL && in->size == was_row->size && in->hash == was_row->hash && in->encoding != was_row->encoding) {
        t->stat_contradicted++;
        return IOTDATA_NODE_CONTENT_ERR_STATE;
    }

    /* A REVOCATION IS NOT A ROW. Destroy the bytes, drop whatever we knew, and keep no trace: a
       stored "this was revoked" is the live flag §3 warns against.
     *
     * AND AN INSERT IN FLIGHT FOR THIS VERY ID IS ABANDONED FIRST, which this path did not do until
     * 2026-12-11 (I.48). `iotdata_node_content_delete()` refuses while a writer is open --
     *
     *     if (c->rx.active && c->rx.id == id) return ERR_STATE;
     *
     * -- correct on its own terms, since bytes being written must not be destroyed under the
     * writer. But the refusal was DISCARDED here, so a revocation arriving mid-transfer took the
     * offer, left the revoked object's partial bytes on disk, held the store's single insert slot
     * until the insert timed out on its own, and counted `stat_revoked` as though all of it had
     * worked. §3 defines a revocation as stopping the offer AND destroying the bytes; this managed
     * only the first, while reporting both.
     *
     * REFUSING IS NOT AVAILABLE HERE, which is what makes this different from the supersede path
     * below. A supersession is re-stated by §3's cadence and will come round again, so that path can
     * decline a description it cannot make true and wait. A DESTROY ORDER MAY NEVER BE REPEATED, so
     * it has to take effect on the one frame that carries it.
     *
     * ABORT RATHER THAN A SYNCHRONOUS TEARDOWN, deliberately: abort marks the insert, and the very
     * next store tick destroys the scratch and frees the slot -- seconds, against the stall
     * tolerance it used to wait. Tearing the insert down from inside this function would mean this
     * module reaching into the insert lifecycle, and that state machine has one owner. */
    if (in->expiry_m == (uint16_t)IOTDATA_CONTENT_EXPIRY_REVOKED) {
        if (iotdata_node_content_insert_active(c)) {
            uint32_t open_id = 0u;
            iotdata_node_content_insert_progress(c, &open_id, NULL, NULL);
            if (open_id == in->id)
                iotdata_node_content_insert_abort(c, IOTDATA_NODE_CONTENT_ERR_STATE);
        }
        /* AND THE COUNTER TELLS THE TRUTH ABOUT THE BYTES, which is the half that cost a debugging
           session the last time it was got wrong (I.34: an advertisement the radio refused counted
           as an origination). `stat_revoked` says the bytes went; if the store still has them, the
           offer went and they did not, and those are different events. */
        const bool deleted = (iotdata_node_content_delete(c, in->id) == IOTDATA_NODE_CONTENT_OK);
        if (row != NULL)
            *row = (iotdata_node_content_manifest_t){ 0 };
        if (deleted || !iotdata_node_content_stat(c, in->id, NULL, NULL))
            t->stat_revoked++;
        else
            t->stat_busy++;
        return IOTDATA_NODE_CONTENT_OK;
    }

    if (in->size == 0u) {
        t->stat_refused++;
        return IOTDATA_NODE_CONTENT_ERR_SIZE;
    }

    /* AND NOTHING SCREENS THE `encoding`, WHICH IS A DECISION AND NOT AN OVERSIGHT. It is a wire
     * field ([type:4][compression:4]) and it is stored and re-emitted verbatim, so a node ends up
     * holding rows for objects it could not itself decode -- which looks like a hole, especially
     * next to the RECEIVE mask where a node states what it accepts.
     *
     * A RELAY MUST HOLD WHAT IT CANNOT DECODE. That is its whole job: it keeps a description so the
     * sensors behind it can discover an object, and it may have no inflate of its own at all.
     * Screening arrivals by what THIS node can decode would make a relay silently useless for
     * exactly the content that most needs relaying.
     *
     * SO THE DECODABILITY QUESTION BELONGS TO WHOEVER DECIDES TO FETCH, not to reception. Holding a
     * row costs one slot; fetching costs airtime, battery and flash, and that is the decision worth
     * screening. Written down here because this is where it looks missing, and because the transfer
     * work is where getting it wrong in either direction will be expensive. */

    /* THE CAPS, on what ARRIVES. See THE SAFETY CAPS above for why each one is here and why none
       of them touches a row we authored ourselves. */
    /* ONE CEILING, FROM TWO SOURCES, AND ONE COUNTER BUMP. The two answer different questions --
       the BUILD cap is how long an expiry we will honour from a stranger at all, the POLICY broom is
       how stale a thing this operator is prepared to go on holding -- and the narrower governs.
       Written as a single clamp because the first version applied them in sequence and billed one
       arriving value to `stat_capped` TWICE when both bit (indefinite, to a week, to ten minutes),
       which makes the counter mean something other than "arrivals we narrowed".
     *
     * INDEFINITE BECOMES THE CEILING rather than being refused: the offer is honoured, for as long
     * as this node is willing to honour one, and the advertiser keeps it alive by saying so again --
     * which §3 requires of it anyway. It cannot be compared with a number, so it is tested for.
     *
     * CLAMPING AT RECEIPT IS WHAT MAKES EVERY REPORTED FIGURE THE EFFECTIVE ONE, because
     * `remaining_m` -- which the description, the listing and four applications' log lines all ask
     * -- is then narrowed in the row itself rather than needing a table it has no access to. The
     * tick's own effective check is the other half: it is what makes a SHORTENED policy bite rows
     * already held. Together they leave exactly one window in which a reported figure can exceed
     * the policy: a row that arrived under a longer broom, between the change and the next tick. */
    uint16_t ceiling = (uint16_t)IOTDATA_NODE_CONTENT_EXPIRY_MAX_M;
    if (t->policy.expire_m != 0u && t->policy.expire_m < ceiling)
        ceiling = t->policy.expire_m;
    uint16_t expiry_m = in->expiry_m;
    if (!in->local && (expiry_m == (uint16_t)IOTDATA_CONTENT_EXPIRY_INDEFINITE || expiry_m > ceiling)) {
        expiry_m = ceiling;
        t->stat_capped++;
    }

    if (row == NULL) {
        /* ANOTHER PACKING OF A FILE WE ALREADY DESCRIBE, and decided before either cap can give a
           row up for it. A duplicate that LOSES is refused with nothing yet touched; one that WINS
           comes back with a slot of its own originator's already freed, which is why neither cap
           below needs to run in that case. */
        iotdata_node_content_manifest_t *victim = NULL;
        const int dup = _iotdata_node_content_manifest_dup(t, c, in, &victim);
        if (dup < 0)
            /* NOT AN ERROR, AND THERE IS NO STATUS FOR "DID NOT WANT IT". What ERR_STATE says is
               that the state of this table is why the statement was not recorded, which is exactly
               true, and `stat_redundant` is what tells this apart from the other refusals on a
               node. Adding a status would have reached the control vocabulary and four callers to
               say something only this counter needs to distinguish. */
            return IOTDATA_NODE_CONTENT_ERR_STATE;
        if (dup > 0)
            row = victim;
        /* ONE ORIGINATOR'S SHARE, counted before a slot is taken: §4 puts the originating station
           in the top twelve bits, so this is free to work out, and without it one broken node
           fills the table and locks everybody else out. A SHARE OF 0 is the deliberate "refuse
           every foreign offer" setting and needs no count to answer. */
        if (row == NULL && !in->local) {
            const uint8_t share = iotdata_node_content_offers_origin_max(t);
            uint32_t mine = 0u;
            for (uint8_t i = 0; i < (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX; i++)
                if (t->m[i].id != 0u && !t->m[i].local && (t->m[i].id >> 12) == (in->id >> 12))
                    mine++;
            if (mine >= (uint32_t)share) {
                /* WITHIN THAT ORIGIN'S OWN ROWS, because evicting anybody else's makes no room
                   under the share that just refused us -- see the chooser's `origin` argument. */
                row = (share == 0u) ? NULL : _iotdata_node_content_manifest_evict(t, c, (uint16_t)(in->id >> 12), _IOTDATA_NODE_CONTENT_FULL_RULE(t->policy.full), now_ms);
                if (row == NULL) {
                    t->stat_crowded++;
                    return IOTDATA_NODE_CONTENT_ERR_FULL;
                }
            }
        }
        /* THE TOTAL CAP, WHICH IS NOT THE TABLE'S SIZE. An operator may hold this node to fewer
           rows than it was dimensioned for, so a free slot in the array is not permission to use
           it: what counts is how many rows are OCCUPIED against the configured maximum. */
        if (row == NULL) {
            if ((uint32_t)iotdata_node_content_manifests_count(t) >= (uint32_t)iotdata_node_content_offers_max(t))
                row = _iotdata_node_content_manifest_evict(t, c, 0u, _IOTDATA_NODE_CONTENT_FULL_RULE(t->policy.full), now_ms);
            else
                row = _iotdata_node_content_manifest_slot(t, 0u);
            if (row == NULL) {
                t->stat_full++;
                return IOTDATA_NODE_CONTENT_ERR_FULL;
            }
        }
    } else {
        t->stat_refreshed++;
    }

    /* -------------------------------------------------------------------------------------------
     * SUPERSEDE: THE BYTES WE HOLD DISAGREE WITH WHAT IS NOW BEING SAID ABOUT THIS ID, so they are
     * not the object this manifest describes and keeping them would mean holding bytes under a size
     * and a hash they will never satisfy.
     *
     * IT IS DOWN HERE, AFTER EVERY REFUSAL, AND THAT IS THE WHOLE POINT. It used to sit above the
     * caps, where it destroyed the bytes and the per-origin cap could then refuse the row -- so a
     * single frame could take an object off a node and leave NOTHING describing what replaced it,
     * on the strength of a statement this module went on to reject. Reachable: `row == NULL` is the
     * only path that refuses, bytes with no row is an ordinary state (a cable insert, an expired
     * description, and since 2026-12-11 an EVICTED one), and a size that disagrees is all it takes.
     * The offers policy made that state routine, which made this worse. Same family as "nothing off
     * the air may touch an offer of ours": destroy first, refuse afterwards.
     *
     * THE ORDERING COSTS ONE THING AND IT IS THE CHEAP ONE. A refusal below can now happen after
     * the cap block has evicted a row to make space -- a heard offer given up for an arrival that
     * did not land. That is a row the next arrival would have taken anyway, against BYTES that may
     * have cost an hour of airtime. When only one of two things can be destroyed on a statement
     * that might be refused, it must not be the bytes.
     *
     * AND THE DELETE'S ANSWER IS READ. It refuses while an insert is live on that id or a consumer
     * is working on it, and the old code ignored that and counted `stat_superseded` anyway -- so a
     * manifest arriving mid-transfer left the row describing a size and hash that the bytes on disk
     * and the transfer in flight both contradicted, with a counter saying the opposite had happened.
     * A description we cannot make true is not recorded: refuse, and let §3's re-statement bring it
     * back when the transfer has finished. THIS IS THE ONE THE TRANSFER WORK WOULD HAVE HIT.
     * ---------------------------------------------------------------------------------------- */
    uint32_t total = 0u, held = 0u;
    const bool holds = iotdata_node_content_stat(c, in->id, &total, &held);
    /* `hash_differs` NEEDS THE ROW and silently reads false without one: with no previous
       description there is nothing to compare an arriving hash against, and hashing what we hold to
       find out would mean reading a whole object on every re-statement -- which arrives as often as
       the holder cares to repeat itself. So a same-size, different-hash arrival for bytes we hold
       but have no row for is taken at its word here, and the disagreement surfaces where it is
       cheap: verify(), at the moment a consumer claims the object. Stated rather than fixed. */
    if (holds && ((total != in->size) || ((was_row != NULL) && was_hash != in->hash))) {
        if (iotdata_node_content_delete(c, in->id) != IOTDATA_NODE_CONTENT_OK) {
            t->stat_busy++;
            return IOTDATA_NODE_CONTENT_ERR_STATE;
        }
        t->stat_superseded++;
    }

    const uint32_t was_id = row->id;
    /* WHEN WE LAST ORIGINATED IT IS THE ROW'S, NOT THE STATEMENT'S. It is how the floor under
       re-origination is measured, so letting an incoming manifest carry it would let an advertiser
       reset our rate limit by talking to us. */
    const uint32_t was_advertised_ms = row->advertised_ms;
    const uint32_t was_advertised_clock_ms = row->advertised_clock_ms; /* its twin: see the row's note */
    *row = *in;
    row->stated_ms = now_ms;
    /* AND THE SAME INSTANT ON THE CLOCK THAT SURVIVES A SLEEP -- see the row's own note. Taken from
       the table rather than passed in, because `*in` is a decoded wire value and has no business
       carrying one of our clocks. */
    row->stated_clock_ms = t->clock_known ? t->clock_ms : 0u;
    /* THE CLAMPED EXPIRY, NOT THE ONE THAT ARRIVED. The cap above computes it; this is where it
       takes effect, and writing *in wholesale without it would honour the advertiser's figure
       after all. */
    row->expiry_m = expiry_m;
    /* A ROW'S OWN FLOOR SURVIVES A RE-DESCRIPTION. author() clears the slot before applying, so
       the carry-over has to come through `in` when there is no row left to read it from -- and an
       incoming manifest carries 0 here, which is why the row's value wins whenever it has one. */
    row->advertised_ms = (was_advertised_ms != 0u) ? was_advertised_ms : in->advertised_ms;
    row->advertised_clock_ms = (was_advertised_clock_ms != 0u) ? was_advertised_clock_ms : in->advertised_clock_ms;
    row->name[IOTDATA_NODE_CONTENT_NAME_MAX] = '\0';
    if (was_id == 0u) {
        if (in->local)
            t->stat_authored++;
        else
            t->stat_heard++;
    }
    return IOTDATA_NODE_CONTENT_OK;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* A ROW AS A MANIFEST TLV VALUE, which is both what goes on the air and what goes in the sidecar.
   One encoder for the two, so a stored description and an advertised one cannot drift, and the
   generation is a parameter because advertise() needs to pack the NEXT one without committing to
   it until the frame has been built. */
/* `generation` AND `expiry_m` ARE BOTH ARGUMENTS, because the three callers want three different
   answers and the difference matters in each: the sidecar stores the STATED expiry so a restore
   gets back what was promised, an advertisement re-states that same number from a fresh
   `stated_ms`, and a LISTING reports what is LEFT (§13's form, §15's nesting), which is a snapshot
   of an offer rather than the offer. Passing them in is what stops that choice being made by
   accident -- a listing that quietly carried the stated expiry would claim a week remained on an
   offer with ten minutes left. */
static inline size_t _iotdata_node_content_manifest_wire(const iotdata_node_content_manifest_t *const m, const uint8_t generation, const uint16_t expiry_m, uint8_t *const buf, const size_t size) {
    if (m == NULL || buf == NULL || m->id == 0u)
        return 0u;
    return iotdata_content_manifest_encode(buf, size,
                                           &(const iotdata_content_manifest_t){
                                               .id = m->id,
                                               .generation = generation,
                                               .size = m->size,
                                               .hash = m->hash,
                                               .sig_id = m->sig_id,
                                               .expiry_m = expiry_m,
                                               .encoding = m->encoding,
                                               .name = m->name,
                                           });
}

// -----------------------------------------------------------------------------------------------------------------------------------------

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE WHOLE TABLE, ACROSS A RESTART -- AS NODE STATE AND NOT AS A SIDECAR
//
// THE SIDECAR BELOW KEEPS AN AUTHORED OFFER BESIDE ITS BYTES, and that is the right home for one:
// an advertiser's description belongs with the file it describes, and restoring it re-derives the
// size and hash from the bytes that are actually there. But it cannot keep a HEARD offer, for a
// structural reason rather than a policy one: a heard offer usually has NO BYTES YET -- hearing is
// what comes before fetching -- so there is nothing for a sidecar to sit beside.
//
// AND A HEARD OFFER IS THE ONE A SLEEPY NODE CANNOT AFFORD TO LOSE. The table is plain RAM, a deep
// sleep reboots the chip, and so a sensor in the field forgot every offer it had been told about
// roughly once a minute. It could therefore never be TOLD TO FETCH one: by the time an operator's
// command arrived the description it named was gone. The requester was unusable on exactly the
// device class it was built for -- and the bench never showed it, because the bench builds with
// NO_SLEEP_DEEP=1.
//
// SO THE TABLE IS NODE STATE (iotdata_node_state.h): native bytes, written and read by the firmware
// only, keyed by a tag, defaulted on a layout change. Not CONFIG -- nobody sets it; not STATUS --
// nobody asks for it. Exactly what that header was written to hold.
//
// WHAT IS STORED, AND WHAT DELIBERATELY IS NOT:
//
//   THE DESCRIPTION, as the MANIFEST TLV value the packer already builds. One encoder for the air,
//   the sidecar and this, which is the rule the sidecar states and the reason it has no version
//   byte of its own: a stored description and an advertised one cannot drift if neither has its
//   own format.
//
//   `local` AND `told`, which are ours and are not on the wire. `local` has to survive because
//   only a local row may be advertised -- restoring an authored offer as a heard one would silence
//   an advertiser permanently.
//
//   THE TWO CONTINUOUS-CLOCK STAMPS, so an age survives. See the row's own note for why these are
//   stamps rather than ages, and why they are not the platform tick.
//
//   NOT THE TICK STAMPS. A stored `stated_ms` is worse than nothing: it reads as an instant in the
//   next boot's clock, which is a different clock. Leaving them out means a restore cannot
//   accidentally trust one -- the field is structurally absent rather than present and ignored.
//
//   NOT THE SIZE OR THE HASH AS AUTHORITY. They ride along inside the packed value because that is
//   what the packer emits, and a restored LOCAL row still has its bytes re-checked by the sidecar
//   path, which is the one that owns that question.
// -----------------------------------------------------------------------------------------------------------------------------------------

/* ONE PACKED DESCRIPTION. The sidecar's own buffer is D_FILESTORE_META_MAX (96) and carries the
   same bytes; this is stated independently because node state has nothing to do with a filestore
   and a build with no filestore at all still persists its table. The assert below is what keeps
   the two honest. */
#define IOTDATA_NODE_CONTENT_MANIFEST_PERSIST_ROW_MAX 64u

typedef struct {
    uint8_t count;                                                                                  /* rows in use, <= MANIFESTS_MAX */
    uint8_t len[IOTDATA_NODE_CONTENT_MANIFESTS_MAX];                                                /* packed bytes per row; 0 = empty */
    uint8_t flags[IOTDATA_NODE_CONTENT_MANIFESTS_MAX];                                              /* bit 0: authored here */
    uint8_t told[IOTDATA_NODE_CONTENT_MANIFESTS_MAX];                                               /* how often it has been said */
    uint32_t stated_clock_ms[IOTDATA_NODE_CONTENT_MANIFESTS_MAX];                                   /* continuous clock, not the tick */
    uint32_t advertised_clock_ms[IOTDATA_NODE_CONTENT_MANIFESTS_MAX];                               /* the same, for the floor */
    uint8_t row[IOTDATA_NODE_CONTENT_MANIFESTS_MAX][IOTDATA_NODE_CONTENT_MANIFEST_PERSIST_ROW_MAX]; /* the MANIFEST value */
} iotdata_node_content_manifests_state_t;

#define IOTDATA_NODE_CONTENT_MANIFEST_PERSIST_LOCAL  0x01u

/* THE TAG AND THE VERSION. A tag is four characters so a dump is readable; the version is bumped
   whenever this struct's LAYOUT moves, because the state loader defaults a block whose stored size
   no longer matches rather than half-trusting it. */
#define IOTDATA_NODE_CONTENT_MANIFESTS_STATE_TAG     0x4F464652u /* "OFFR" */
#define IOTDATA_NODE_CONTENT_MANIFESTS_STATE_VERSION 1u

/* PACK THE LIVE TABLE INTO THE IMAGE. Called whenever the table changed, which is cheap and in RAM;
 * the write itself is the state store's business and happens on its own cadence.
 *
 * AN EMPTY ROW PACKS AS len 0 AND NOT AS A GAP TO BE CLOSED, so a row's slot is stable across a
 * save: the table's own ordering carries meaning to nothing, but keeping slots still makes a
 * restore diffable against what was stored, which is worth more than eight bytes. */
static inline size_t iotdata_node_content_manifests_persist_pack(const iotdata_node_content_manifests_t *const t, iotdata_node_content_manifests_state_t *const out) {
    if (t == NULL || out == NULL)
        return 0u;
    *out = (iotdata_node_content_manifests_state_t){ 0 };
    size_t packed = 0u;
    for (size_t i = 0; i < (size_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX; i++) {
        const iotdata_node_content_manifest_t *const m = &t->m[i];
        if (m->id == 0u)
            continue;
        /* THE STATED EXPIRY AND THE ROW'S OWN GENERATION, which is the sidecar's choice and is
           right for the same reason: a restore must get back what was PROMISED, not what happens
           to be left of it, and a generation that restarted would re-use a number relays still
           remember -- the precise failure the generation exists to prevent. */
        const size_t n = _iotdata_node_content_manifest_wire(m, m->generation, m->expiry_m, out->row[i], sizeof(out->row[i]));
        if (n == 0u)
            continue; /* would not fit or would not pack: a row we cannot store is left out, not half-stored */
        out->len[i] = (uint8_t)n;
        out->flags[i] = m->local ? (uint8_t)IOTDATA_NODE_CONTENT_MANIFEST_PERSIST_LOCAL : 0u;
        out->told[i] = m->told;
        out->stated_clock_ms[i] = m->stated_clock_ms;
        out->advertised_clock_ms[i] = m->advertised_clock_ms;
        packed++;
    }
    out->count = (uint8_t)packed;
    return packed;
}

/* AND BACK, INTO A TABLE THAT MAY ALREADY HOLD ROWS. Returns how many were taken.
 *
 * `clock_ms` IS THIS BOOT'S CONTINUOUS CLOCK and `now_ms` the platform tick. Both are needed and
 * they answer different questions: the clock says how old a stored row is, the tick is what the
 * row's live timing fields have to be expressed in from here on.
 *
 * THE THREE CASES, and the middle one is the whole reason the clock is stored:
 *
 *   A STAMP WE CAN USE (0 < stamp <= clock_ms): the row's age is clock_ms - stamp, and after a DEEP
 *   SLEEP that is exact -- the clock is RTC-held and was fed the sleep. The row is re-anchored to
 *   `now_ms - age`, so its expiry carries on from where it really was.
 *
 *   A STAMP IN THE FUTURE (stamp > clock_ms): this clock restarted under us, which is what pulling
 *   the power does to RTC memory. The age cannot be known, so the row is re-anchored to NOW and
 *   lives out its stated expiry again. Conservative in the one direction that cannot lose data: an
 *   offer kept slightly too long can still be fetched or swept, where one expired too early is
 *   simply gone.
 *
 *   NO STAMP AT ALL (0): the owner never fed a clock in. Same treatment, same reason.
 *
 * AGE IS CLAMPED TO THE STATED EXPIRY rather than allowed to exceed it, so a row restored past its
 * promise expires on the next sweep instead of arriving with a negative life and reading as fresh
 * through unsigned arithmetic. */
static inline int iotdata_node_content_manifests_persist_restore(iotdata_node_content_manifests_t *const t, const iotdata_node_content_manifests_state_t *const in, const uint32_t clock_ms, const uint32_t now_ms) {
    if (t == NULL || in == NULL)
        return 0;
    int taken = 0;
    for (size_t i = 0; i < (size_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX; i++) {
        if (in->len[i] == 0u || in->len[i] > sizeof(in->row[i]))
            continue;
        iotdata_content_manifest_t w = { 0 };
        if (!iotdata_content_manifest_decode(in->row[i], (size_t)in->len[i], &w))
            continue; /* a row we cannot read is dropped, not guessed at */
        if (w.id == 0u)
            continue;
        /* THE LIVE ROW WINS, ALWAYS. slot(t, id) FINDS a row and does not make one -- so a non-NULL
           answer here means this boot has already heard this id, and a stored description must not
           overwrite something fresher off the air. Boot order is not guaranteed either way, so the
           rule has to hold whichever happens first. */
        if (_iotdata_node_content_manifest_slot(t, w.id) != NULL)
            continue;
        /* AND slot(t, 0) IS HOW A FREE ONE IS TAKEN, which is this module's own idiom for it (see
           the full-table path in on_wire). NOTHING IS EVICTED to make room for a stored row: a live
           offer outranks a remembered one, and a restore that displaced one would make a reboot a
           way to lose what the node can currently hear. */
        iotdata_node_content_manifest_t *const row = _iotdata_node_content_manifest_slot(t, 0u);
        if (row == NULL) {
            t->stat_full++;
            continue;
        }
        const uint32_t stamp = in->stated_clock_ms[i];
        const bool usable = (stamp != 0u) && (stamp <= clock_ms);
        uint32_t age_ms = usable ? (clock_ms - stamp) : 0u;
        const uint32_t life_ms = (w.expiry_m == IOTDATA_CONTENT_EXPIRY_INDEFINITE) ? 0u : ((uint32_t)w.expiry_m * 60u * 1000u);
        if (life_ms != 0u && age_ms > life_ms)
            age_ms = life_ms;
        *row = (iotdata_node_content_manifest_t){
            .id = w.id,
            .size = w.size,
            .hash = w.hash,
            .sig_id = w.sig_id,
            .expiry_m = w.expiry_m,
            .generation = w.generation,
            .encoding = w.encoding,
            .stated_ms = now_ms - age_ms,
            .stated_clock_ms = usable ? stamp : clock_ms,
            .advertised_ms = 0u, /* unknown in this boot's tick: the floor starts again, which only ever delays an origination */
            .advertised_clock_ms = in->advertised_clock_ms[i],
            .local = (in->flags[i] & IOTDATA_NODE_CONTENT_MANIFEST_PERSIST_LOCAL) != 0u,
            .told = in->told[i],
        };
        _iotdata_node_content_manifest_name(row->name, w.name);
        taken++;
    }
    return taken;
}

_Static_assert((unsigned)IOTDATA_NODE_CONTENT_MANIFEST_PERSIST_ROW_MAX >= (unsigned)D_FILESTORE_META_MAX / 2u, "a persisted description is far smaller than the sidecar's buffer -- check the packer did not grow");
/* PACK, AND SAY WHETHER ANYTHING MOVED. The one call an owner needs on its tick: it keeps the
 * registered image current and returns true exactly when the stored bytes would differ.
 *
 * WHY CHANGE DETECTION AND NOT JUST touch(): the state store writes at most every
 * IOTDATA_NODE_STATE_SAVE_MS when anything is dirty, so an owner that touched on every tick would
 * rewrite flash every minute for the life of the node, for a table that changes a few times a week.
 * A node is expected to run for years on one battery and one flash part; that is not a cost worth
 * paying for an offer nobody restated.
 *
 * A CRC AND NOT A memcmp AGAINST A SECOND COPY, because the second copy would be another ~600 bytes
 * of RAM on the smallest device here to answer a yes/no question. The mark is the caller's to hold
 * and starts at zero, which no real packing collides with usefully -- a first call therefore always
 * reports a change, which is correct: nothing has been written yet. */
static inline bool iotdata_node_content_manifests_persist_sync(const iotdata_node_content_manifests_t *const t, iotdata_node_content_manifests_state_t *const image, uint64_t *const mark) {
    if (t == NULL || image == NULL || mark == NULL)
        return false;
    (void)iotdata_node_content_manifests_persist_pack(t, image);
    const uint64_t now = _iotdata_crc64((const uint8_t *)image, sizeof(*image), _IOTDATA_CRC64_INIT);
    if (now == *mark)
        return false;
    *mark = now;
    return true;
}

/* WHETHER IT FITS THE STATE STORE IS NOT ASSERTED HERE, deliberately. This module knows nothing
   about iotdata_node_state.h -- the OWNER registers the block -- and an assert guarded on a macro
   that may not be visible is worse than none: it would compile away silently on exactly the builds
   that needed it. iotdata_node_state_insert() returns false when a block will not fit, and every
   caller in this tree already checks that, which is a refusal at startup on the real figure
   instead of a guess at compile time. */

/* THE SIDECAR. A description beside the bytes, so it outlives a restart -- and it IS a MANIFEST
   TLV value, which means one encoder serves the air and the store both, and §3's forward
   compatibility comes free. The size and the hash are re-derived on restore and never trusted
   from here; the NAME and the GENERATION are what only this can carry. */
static inline void _iotdata_node_content_manifest_save(const iotdata_node_content_t *const c, const iotdata_node_content_manifest_t *const m) {
    if (c != NULL && c->backend != NULL && c->backend->meta_write != NULL && m != NULL && m->id != 0u) {
        uint8_t buf[D_FILESTORE_META_MAX];
        const size_t n = _iotdata_node_content_manifest_wire(m, m->generation, m->expiry_m, buf, sizeof(buf));
        if (n > 0u)
            (void)c->backend->meta_write(c->backend->ctx, m->id, buf, n);
    }
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* STOPS DESCRIBING WHAT WE NO LONGER OFFER, without touching the bytes. The counterpart of
   _save(), and the reason it exists is a restart: a local offer that expired out of the table came
   straight back from its sidecar on the next boot, so the SAME offer lived for ten minutes or
   forever depending on whether anybody power-cycled the node. Withdrawing has to be durable or it
   is not withdrawing. */
static inline void _iotdata_node_content_manifest_sidecar_forget(const iotdata_node_content_t *const c, const uint32_t id) {
    if (c != NULL && c->backend != NULL && c->backend->meta_write != NULL && id != 0u)
        (void)c->backend->meta_write(c->backend->ctx, id, NULL, 0u); /* a zero-length write clears it */
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* TELL THE TABLE WHO WE ARE, AGAIN. The station was taken once at init() and never afterwards, and
 * it is a COPY of a value that lives in the node layer and CHANGES: `iotdata_node_station_adopt()`
 * re-stations a node from a SETTINGS frame off the air (relay_node.h, and the gateway does the same),
 * and `iotdata_node_station_restore()` does it from settings at boot. Boot order is fine -- the
 * restore runs before content_begin -- but an adoption at RUNTIME left this table comparing against
 * the station the node used to be, which is the worst direction for it to be wrong in:
 *
 *   - OUR OWN IDS UNDER THE NEW STATION STOP BEING PROTECTED. §8 has no authenticity in a manifest,
 *     so "nothing off the air may touch an offer of ours" is the only thing standing between a
 *     38-byte revocation and a gateway's image -- and with a stale station `_is_ours` answers false
 *     for every one of them. A node that was just commissioned into a fleet is exactly the node
 *     running with that guard pointed somewhere else.
 *   - AND FOREIGN OFFERS IN THE OLD STATION'S RANGE GET REFUSED as ERR_STATION, counted as
 *     `stat_foreign` -- which reads as somebody claiming our content when it is us holding the wrong
 *     idea of who we are.
 *   - author() REFUSES OUR OWN NEW IDS for the same reason, and would permit ids we no longer own.
 *
 * SO IT IS RE-ASSERTED ON THE TICK rather than pushed by a setter at each adoption site. Same
 * reasoning as the offers policy: a value re-stated every pass cannot go stale, and cannot be
 * forgotten by the third application to wire this up. 0 is accepted and means "not told", which is
 * what init already meant by it -- a node that genuinely does not know its station yet must not have
 * a guess written in.
 *
 * A CHANGE DROPS OUR OWN ROWS THAT ARE NO LONGER OURS, and that is not tidying. §4 gives an id's top
 * twelve bits to its originating station, so after re-stationing, a `local` row under the OLD
 * station's range describes content we are no longer entitled to advertise -- and advertising it
 * would be this node claiming another station's ids, which is the exact thing author() above
 * refuses. `station_adopt` already treats adoption as becoming a new node (it resets the sequence);
 * this is the same thought applied to what we were offering. The BYTES stay: they are still on the
 * disk and still ours to hand over by cable, and destroying content because a node was renumbered
 * would be a far worse trade than leaving it undescribed. */
/* FORGET AN OFFER AND KEEP WHAT IT DESCRIBED: -1 no such offer, 0 a heard one, 1 one of ours.
 *
 * THE THIRD WAY AN OFFER GOES, and the three differ only in what they take with them -- forget
 * keeps the bytes and says nothing, expire does the same on a clock, revoke destroys them and tells
 * everybody. See IOTDATA_NODE_ACTION_CONTENT_FORGET for why nothing else could do this: an offer a
 * node was TOLD about by somebody else could previously only be got rid of by WAITING.
 *
 * IT IS EXACTLY WHAT AN EXPIRY DOES, which is the reason to trust it rather than a new path: the
 * row goes, our own sidecar goes with it (or the next boot restores the very offer just dropped --
 * the bug that made an offer's life depend on whether anybody power-cycled the node), and the bytes
 * are left where they are. An operator who wants those gone has `delete`, and wanting both is two
 * commands because they are two decisions.
 *
 * NO STATION CHECK, AND THAT IS THE POINT. §8's rule is about what a FRAME off the air may do to
 * our rows; this is an operator at this node's own console saying what this node will carry, and a
 * heard offer is the case it exists for. Nothing here can reach the content of another station --
 * the bytes are untouched -- so there is nothing for that rule to protect. */
static inline int iotdata_node_content_manifest_forget(iotdata_node_content_manifests_t *const t, const iotdata_node_content_t *const c, const uint32_t id) {
    if (t == NULL || id == 0u)
        return -1;
    iotdata_node_content_manifest_t *const row = _iotdata_node_content_manifest_slot(t, id);
    if (row == NULL)
        return -1;
    const bool ours = row->local;
    if (ours)
        _iotdata_node_content_manifest_sidecar_forget(c, id);
    *row = (iotdata_node_content_manifest_t){ 0 };
    t->stat_forgotten++;
    return ours ? 1 : 0;
}

static inline int iotdata_node_content_manifests_station_set(iotdata_node_content_manifests_t *const t, const iotdata_node_content_t *const c, const uint16_t station) {
    int gone = 0;
    if (t == NULL || station == t->station)
        return 0;
    t->station = station;
    if (station == 0u)
        return 0; /* "not told" turns the checks off; it does not disown anything */
    for (uint8_t i = 0; i < (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX; i++)
        if (t->m[i].id != 0u && t->m[i].local && (uint16_t)(t->m[i].id >> 12) != station) {
            _iotdata_node_content_manifest_sidecar_forget(c, t->m[i].id);
            t->m[i] = (iotdata_node_content_manifest_t){ 0 };
            t->stat_disowned++;
            gone++;
        }
    return gone;
}

static inline iotdata_node_content_status_t iotdata_node_content_manifest_author(iotdata_node_content_manifests_t *const t, iotdata_node_content_t *const c, const uint32_t id, const char *const name, const uint8_t encoding,
                                                                                 const uint16_t expiry_m, const uint32_t sig_id, const uint32_t now_ms) {
    if (t == NULL)
        return IOTDATA_NODE_CONTENT_ERR_STATE;
    if (!iotdata_node_content_id_is_valid(id) || sig_id > (uint32_t)IOTDATA_CONTENT_ID_MAX || (sig_id != (uint32_t)IOTDATA_CONTENT_SIG_NONE && !iotdata_node_content_id_is_valid(sig_id))) {
        t->stat_refused++;
        return IOTDATA_NODE_CONTENT_ERR_ID;
    }
    /* AND IT HAS TO BE AN ID WE ARE ENTITLED TO. §4 gives the top twelve bits to the originating
       station, so describing content under another station's id is claiming to be that station --
       after which we would refuse its own updates and revocations and serve the bytes anyway. */
    if (t->station != 0u && !_iotdata_node_content_manifest_is_ours(t, id)) {
        t->stat_foreign++;
        return IOTDATA_NODE_CONTENT_ERR_STATION;
    }
    uint64_t crc = 0u;
    uint32_t len = 0u;
    const iotdata_node_content_status_t rc = iotdata_node_content_checksum(c, id, &crc, &len);
    if (rc != IOTDATA_NODE_CONTENT_OK) {
        t->stat_refused++;
        return rc;
    }
    if (len > (uint32_t)IOTDATA_CONTENT_SIZE_MAX) {
        t->stat_refused++;
        return IOTDATA_NODE_CONTENT_ERR_SIZE;
    }
    /* THE GENERATION CARRIES OVER from whatever we said last, so re-authoring an offer -- a new
       name, a longer expiry -- does not reset the counter that is there to make each origination
       differ from the last. */
    const iotdata_node_content_manifest_t *const was = iotdata_node_content_manifest_find(t, id);
    iotdata_node_content_manifest_t in = {
        .id = id,
        .size = len,
        .hash = crc,
        .sig_id = sig_id,
        .expiry_m = expiry_m,
        .generation = (was != NULL) ? was->generation : 0u,
        /* AND SO DOES WHEN WE LAST SAID IT, or re-describing an offer would reset the floor and a
           loop that re-authors could originate as fast as it liked. */
        .advertised_ms = (was != NULL) ? was->advertised_ms : 0u,
        .advertised_clock_ms = (was != NULL) ? was->advertised_clock_ms : 0u,
        .encoding = encoding,
        .local = true,
    };
    if (name != NULL)
        _iotdata_node_content_manifest_name(in.name, name);
    /* A row we already own would be refused by apply()'s own-offer rule, which is about hearing it
       back off the air rather than about re-authoring it. Clearing it first makes the re-author the
       ordinary path it is. */
    iotdata_node_content_manifest_t *const slot = _iotdata_node_content_manifest_slot(t, id);
    if (slot != NULL && slot->local)
        *slot = (iotdata_node_content_manifest_t){ 0 };
    const iotdata_node_content_status_t arc = _iotdata_node_content_manifest_apply(t, c, &in, now_ms);
    /* AND IT SURVIVES A RESTART. The description is the one thing here that cannot be re-derived
       from the bytes, so it goes beside them -- see THE SIDECAR, below. */
    if (arc == IOTDATA_NODE_CONTENT_OK)
        _iotdata_node_content_manifest_save(c, iotdata_node_content_manifest_find(t, id));
    return arc;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline iotdata_node_content_status_t iotdata_node_content_manifest_on_wire(iotdata_node_content_manifests_t *const t, iotdata_node_content_t *const c, const uint8_t *const val, const size_t vlen, const uint32_t now_ms,
                                                                                  uint32_t *const id_out) {
    if (id_out != NULL)
        *id_out = 0u;
    iotdata_content_manifest_t w;
    if (!iotdata_content_manifest_decode(val, vlen, &w)) {
        if (t != NULL)
            t->stat_refused++;
        return IOTDATA_NODE_CONTENT_ERR_STATE;
    }
    if (id_out != NULL)
        *id_out = w.id;
    iotdata_node_content_manifest_t in = {
        .id = w.id,
        .size = w.size,
        .hash = w.hash,
        .sig_id = w.sig_id,
        .expiry_m = w.expiry_m,
        .generation = w.generation,
        .encoding = w.encoding,
        .local = false,
    };
    /* The wire name points into the frame; a row has to own its own copy, truncated to what a row
       can hold. */
    _iotdata_node_content_manifest_name(in.name, (w.name != NULL) ? w.name : "");
    return _iotdata_node_content_manifest_apply(t, c, &in, now_ms);
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* WITHDRAWING OUR OWN OFFER AND DESTROYING WHAT IS BEHIND IT, which is the one operation that
   does both. It goes through apply() like everything else, with local set -- which is also what
   gets it past the rule that nothing off the air may touch an offer of ours. */
static inline iotdata_node_content_status_t iotdata_node_content_manifest_revoke(iotdata_node_content_manifests_t *const t, iotdata_node_content_t *const c, const uint32_t id, const uint32_t now_ms) {
    if (t == NULL)
        return IOTDATA_NODE_CONTENT_ERR_STATE;
    if (!iotdata_node_content_id_is_valid(id)) {
        t->stat_refused++;
        return IOTDATA_NODE_CONTENT_ERR_ID;
    }
    return _iotdata_node_content_manifest_apply(t, c, &(const iotdata_node_content_manifest_t){ .id = id, .size = 0u, .expiry_m = (uint16_t)IOTDATA_CONTENT_EXPIRY_REVOKED, .local = true }, now_ms);
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline iotdata_node_content_status_t iotdata_node_content_manifest_verify(const iotdata_node_content_manifests_t *const t, iotdata_node_content_t *const c, const uint32_t id) {
    const iotdata_node_content_manifest_t *const m = iotdata_node_content_manifest_find(t, id);
    if (m == NULL)
        return IOTDATA_NODE_CONTENT_ERR_STATE;
    uint64_t crc = 0u;
    uint32_t len = 0u;
    const iotdata_node_content_status_t rc = iotdata_node_content_checksum(c, id, &crc, &len);
    if (rc == IOTDATA_NODE_CONTENT_ERR_ABSENT)
        return rc;
    /* SIZE BEFORE CHECKSUM, and the order is the whole point: a fragment sums to something, and
       reporting that as a checksum failure would tell a node to throw away a transfer that is
       merely unfinished. checksum() already distinguishes the two; this adds the manifest's own
       size to the comparison, since the store's idea of `total` came from whoever created the file
       and need not be the offer's. */
    if (rc != IOTDATA_NODE_CONTENT_OK || len != m->size)
        return IOTDATA_NODE_CONTENT_ERR_SIZE;
    return (crc == m->hash) ? IOTDATA_NODE_CONTENT_OK : IOTDATA_NODE_CONTENT_ERR_CHECKSUM;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline size_t iotdata_node_content_manifest_advertise(iotdata_node_content_manifests_t *const t, iotdata_node_content_t *const c, const uint32_t id, uint8_t *const buf, const size_t size, const uint32_t now_ms) {
    if (t == NULL || buf == NULL)
        return 0u;
    iotdata_node_content_manifest_t *const row = _iotdata_node_content_manifest_slot(t, id);
    if (row == NULL || row->id == 0u || !row->local)
        return 0u;
    /* THE FLOOR, and it is not airtime: four bits of generation exhaust in sixteen originations,
     * and the seventeenth reuses a value a relay may still be holding -- after which the offer is
     * deduped away. `advertised_ms` of 0 is "never", so the first origination after an author or a
     * restart is always allowed; what is refused is coming round again too fast.
     *
     * COMPILED OUT WHEN THE FLOOR IS ZERO, which is how a build says it does not want one -- a
     * bench re-originates several times a second to test reach. Written as #if rather than a
     * runtime 0 because an unsigned `< 0` is a warning, and the warning is right. */
#if IOTDATA_NODE_CONTENT_READVERTISE_MIN_S > 0u
    if (row->advertised_ms != 0u) {
        const int32_t since_ms = (int32_t)(now_ms - row->advertised_ms);
        if (since_ms >= 0 && (uint32_t)since_ms < (uint32_t)IOTDATA_NODE_CONTENT_READVERTISE_MIN_S * 1000u) {
            t->stat_tooSoon++;
            return 0u;
        }
    }
#endif
    /*
     * THE BYTES CAN BE REPLACED UNDER AN OFFER, and until this check they were: a cable insert over
     * an id that was already offered left the row describing the OLD object's size and hash, and
     * the node went on advertising that description of bytes it no longer holds. Every requester
     * would fetch, check the advertised hash against what arrived, and throw the transfer away --
     * a failure that looks like a radio problem and is not one.
     *
     * DROPPED, NOT QUIETLY CORRECTED. Re-deriving the size and hash here would be easy and would be
     * wrong: the NAME cannot be re-derived, and carrying the old one over is exactly the mistake
     * d_module_filestore.h forbids where it makes create() clear the sidecar -- "calling a bundle
     * somebody just dropped there by the old one's name". Whoever replaces the bytes describes them
     * again. This is that rule, one layer up, for the copy of the description that lives in RAM.
     *
     * ERR_STATE is not a mismatch and cannot happen here: it means verify() had no row to compare,
     * and we are holding the row.
     */
    const iotdata_node_content_status_t fresh = iotdata_node_content_manifest_verify(t, c, id);
    if (fresh == IOTDATA_NODE_CONTENT_ERR_ABSENT || fresh == IOTDATA_NODE_CONTENT_ERR_SIZE || fresh == IOTDATA_NODE_CONTENT_ERR_CHECKSUM) {
        _iotdata_node_content_manifest_sidecar_forget(c, id);
        *row = (iotdata_node_content_manifest_t){ 0 };
        t->stat_stale++;
        return 0u;
    }
    const uint8_t next = (uint8_t)((row->generation + 1u) & (uint8_t)IOTDATA_CONTENT_TAG_MAX);
    const size_t n = _iotdata_node_content_manifest_wire(row, next, row->expiry_m, buf, size);
    if (n == 0u)
        return 0u;
    /* Only once the frame is actually built: a bump spent on a manifest that would not fit the
       buffer would make the next one look like a refresh of something nobody ever heard. */
    row->generation = next;
    row->stated_ms = now_ms;                                  /* we are re-stating the offer, so the offset runs from now */
    row->stated_clock_ms = t->clock_known ? t->clock_ms : 0u; /* and on the clock that outlives a sleep */
    row->advertised_ms = now_ms;                              /* and the floor runs from here, not from when it was described */
    if (row->advertised_ms == 0u)                             /* a clock of exactly 0 would read as "never originated" */
        row->advertised_ms = 1u;
    row->advertised_clock_ms = t->clock_known ? t->clock_ms : 0u;
    if (t->clock_known && row->advertised_clock_ms == 0u)
        row->advertised_clock_ms = 1u; /* the same sentinel, for the same reason, on the other clock */
    t->stat_advertised++;
    /* COUNTED HERE AND NOT IN due(), because this is the origination: an operator advertise goes
       through this same function and must count too, or `content-advertise` would reset the count
       and then not spend one of it. Saturating, so a build with the cap off cannot wrap it into
       looking under the cap again. */
    if (row->told < 0xFFu)
        row->told++;
#if IOTDATA_NODE_CONTENT_READVERTISE_MAX > 0u
    if (row->told == (uint8_t)IOTDATA_NODE_CONTENT_READVERTISE_MAX)
        t->stat_toldEnough++; /* ONCE, as it crosses: a run of these is a fleet that stopped listening */
#endif
    /* AND THE SIDECAR FOLLOWS THE BUMP, which is the one thing about an offer that must survive a
       restart exactly: a table starting from zero would re-use a generation relays still remember,
       and a byte-identical advertisement is thrown by every one of them. One store write per
       origination, and originations are hours apart (§3: "a few frames a week"). */
    _iotdata_node_content_manifest_save(c, row);
    return n;
}

static inline size_t iotdata_node_content_manifest_advertise_revoke(const uint32_t id, uint8_t *const buf, const size_t size) {
    const iotdata_content_manifest_t w = { .id = id, .size = 0u, .expiry_m = (uint16_t)IOTDATA_CONTENT_EXPIRY_REVOKED };
    return iotdata_content_manifest_encode(buf, size, &w);
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline int iotdata_node_content_manifests_restore(iotdata_node_content_manifests_t *const t, iotdata_node_content_t *const c, const uint32_t now_ms) {
    if (t == NULL || c == NULL || c->backend == NULL || c->backend->meta_read == NULL)
        return 0;
    int back = 0;
    uint32_t cursor = 0u, id = 0u, total = 0u, held = 0u;
    const char *owner = NULL;
    /* A COPY OF THE IDS FIRST, for begin()'s reason: author() writes to the store, and a backend's
       iterate() cannot be expected to survive that mid-walk. */
    uint32_t ids[IOTDATA_NODE_CONTENT_TABLE_MAX];
    uint8_t n = 0;
    while (n < (uint8_t)IOTDATA_NODE_CONTENT_TABLE_MAX && iotdata_node_content_iterate(c, &cursor, &id, &total, &held, &owner))
        if (!iotdata_node_content_id_is_scratch(id))
            ids[n++] = id;
    for (uint8_t i = 0; i < n; i++) {
        uint8_t buf[D_FILESTORE_META_MAX];
        const int got = c->backend->meta_read(c->backend->ctx, ids[i], buf, sizeof(buf));
        if (got > 0) {
            iotdata_content_manifest_t w;
            if (iotdata_content_manifest_decode(buf, (size_t)got, &w) && w.id == ids[i]) {
                /* THE GENERATION CARRIES OVER AND THE REST IS RE-DERIVED. author() re-reads the size and
                   the hash from the store, so passing the stored ones would be pointless -- and passing
                   them would be the bug this is written to avoid. */
                iotdata_node_content_manifest_t *const slot = _iotdata_node_content_manifest_slot(t, ids[i]);
                if (slot == NULL && iotdata_node_content_manifest_author(t, c, ids[i], w.name, w.encoding, w.expiry_m, w.sig_id, now_ms) == IOTDATA_NODE_CONTENT_OK) {
                    iotdata_node_content_manifest_t *const row = _iotdata_node_content_manifest_slot(t, ids[i]);
                    if (row != NULL)
                        row->generation = w.generation;
                    back++;
                }
            }
        }
    }
    return back;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* SAY IT AGAIN, FROM THE TOP: clear the count the cadence stops on, so an offer that has been
   stated its maximum number of times can be re-stated on demand. This is what makes the cap safe
   rather than a risk -- going quiet loses nothing, because somebody can always ask again -- and it
   is why the cap needed no revocation, no flag on the wire and no way for a holder to notice.
   IT IS NOT AN ADVERTISEMENT and spends no generation: it clears a counter. The caller then
   advertises, and that origination counts as the first of the new run.
   A RE-DESCRIPTION RESETS IT TOO, without coming through here: author() applies a fresh row and
   `told` is one of the fields that does not survive, because describing an offer again is a new
   statement of a new thing rather than a repeat of an old one. */
static inline bool iotdata_node_content_manifest_retell(iotdata_node_content_manifests_t *const t, const uint32_t id) {
    if (t == NULL)
        return false;
    iotdata_node_content_manifest_t *const row = _iotdata_node_content_manifest_slot(t, id);
    if (row == NULL || row->id == 0u)
        return false;
    row->told = 0u;
    return true;
}

/* THAT ONE NEVER LEFT, SO IT WAS NEVER SAID. The opposite of retell() and far narrower: retell()
   clears a whole run on an operator's say-so, this reverses ONE statement that turned out not to
   have happened. advertise() has to commit at BUILD time -- the bump and the bytes must agree, and
   nothing below it knows whether a radio will take the frame -- so a caller that gets a refusal
   from its transmit has no other way to tell the truth afterwards.
   WHAT IT TAKES BACK, AND WHAT IT LEAVES SPENT. `told` and `stat_advertised` both claim an
   audience heard something, and nobody did, so they come back. The GENERATION stays spent and so
   does `advertised_ms`: that value was burned into bytes which may already be half out of a
   buffer, and re-using it on the next tick is the one outcome actually worth avoiding. Four bits
   wrapping at sixteen is cheap. Eight statements against a twelve-hour cadence is not, which is
   why `told` is the one that may not be allowed to drift -- see I.34, which is what this is for.
   NO STORE WRITE, because the sidecar holds the wire form, generation and expiry, and neither
   moved. `told` has always been RAM-only: a restart starts the run from the top anyway. */
static inline bool iotdata_node_content_manifest_untell(iotdata_node_content_manifests_t *const t, const uint32_t id) {
    if (t == NULL)
        return false;
    iotdata_node_content_manifest_t *const row = _iotdata_node_content_manifest_slot(t, id);
    if (row == NULL || row->id == 0u)
        return false;
    /* stat_advertised ALWAYS went up, so it always comes back down. `told` has two values where it
       did not move: 0xFF, where advertise()'s own saturating guard skipped it, and 0, which cannot
       follow an origination but can follow a re-description that reset the row underneath us. */
    if (t->stat_advertised > 0u)
        t->stat_advertised--;
#if IOTDATA_NODE_CONTENT_READVERTISE_MAX > 0u
    /* THE CROSSING FIRES ONCE, so stepping back over it has to un-fire it, or an offer refused at
       the cap and later re-stated would report two fleets that stopped listening where there is one. */
    if (row->told == (uint8_t)IOTDATA_NODE_CONTENT_READVERTISE_MAX && t->stat_toldEnough > 0u)
        t->stat_toldEnough--;
#endif
    if (row->told > 0u && row->told < 0xFFu)
        row->told--;
    return true;
}

/*
 * WHICH OF OUR OWN OFFERS IS DUE TO BE SAID AGAIN, or 0 if none is. The caller originates it --
 * only the layer holding the originate callback can -- and this is the half that can be decided
 * from the table alone.
 *
 * ONE AT A TIME, OLDEST FIRST, because the alternative is a burst: a node with four offers coming
 * up at once would put four frames on the air back to back, which at 2.4 kbps is three seconds of
 * self-collision. The caller ticks, gets one, and comes back.
 *
 * A ROW THAT HAS NEVER BEEN ORIGINATED IS DUE IMMEDIATELY. That is what makes an offer restored
 * from a sidecar announce itself after a restart without anybody asking, which is the whole point
 * of persisting it.
 */
static inline uint32_t iotdata_node_content_manifest_due(const iotdata_node_content_manifests_t *const t, const uint32_t now_ms) {
    if (t == NULL || (uint32_t)IOTDATA_NODE_CONTENT_READVERTISE_S == 0u)
        return 0u;
    uint32_t id = 0u, oldest_ms = 0u;
    for (uint8_t i = 0; i < (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX; i++) {
        const iotdata_node_content_manifest_t *const m = &t->m[i];
#if IOTDATA_NODE_CONTENT_READVERTISE_MAX > 0u
        /* SAID ENOUGH TIMES ALREADY: the cadence leaves it alone. The offer still STANDS -- it is
           in the table, it will be served to anybody who asks, and it expires on its own clock --
           and what has stopped is only this node volunteering it. That distinction is the whole
           design: a cap on SAYING is not a revocation, so nothing downstream has to be told. */
        if (m->told < (uint8_t)IOTDATA_NODE_CONTENT_READVERTISE_MAX)
#endif
            if (m->id != 0u && m->local) {
                if (m->advertised_ms != 0u) {
                    const int32_t since_ms = (int32_t)(now_ms - m->advertised_ms);
                    if (since_ms >= 0 && (uint32_t)since_ms >= (uint32_t)IOTDATA_NODE_CONTENT_READVERTISE_S * 1000u)
                        if (id == 0u || (uint32_t)since_ms > oldest_ms) {
                            oldest_ms = (uint32_t)since_ms;
                            id = m->id;
                        }
                } else {
                    /* never originated: due now, and ahead of anything merely overdue */
                    if (id == 0u || oldest_ms != 0xFFFFFFFFu) {
                        oldest_ms = 0xFFFFFFFFu;
                        id = m->id;
                    }
                }
            }
    }
    return id;
}

/*
 * EXPIRY, AND WHAT IT MEANS DEPENDS ON WHOSE OFFER IT IS.
 *
 * A HEARD offer expiring is the ordinary case: we stop believing a statement somebody else made,
 * and §3 puts a clock on it precisely so a cache cannot keep an offer alive by remembering it. The
 * bytes stay -- we may well have fetched them, and nobody asked us to throw them away.
 *
 * OUR OWN offer expiring is a WITHDRAWAL, and the operator meant it: "offer this for ten minutes"
 * is not advice to recipients, it is an instruction to us. So the description goes from the
 * sidecar too, or the next boot restores the very offer that just lapsed -- which is what used to
 * happen, making an offer's life depend on whether anybody power-cycled the node. That is the
 * whole difference from a revocation, which also destroys the bytes and tells everybody:
 *
 *     revoke   withdraw + destroy the bytes + announce it
 *     expire   withdraw + keep the bytes + say nothing
 *
 * The bytes surviving both is deliberate: what we HOLD and what we OFFER are different questions,
 * and only revoke answers the first one.
 */
/* `c` IS NOT CONST ANY MORE, and the reason is the trim below: choosing a victim asks the store who
   OWNS a row and whether it is holding bytes for one, and the store answers those through accessors
   that take a mutable handle. Nothing here writes to it. */
static inline int iotdata_node_content_manifests_tick(iotdata_node_content_manifests_t *const t, iotdata_node_content_t *const c, const uint32_t now_ms) {
    int gone = 0;
    if (t == NULL)
        return 0;
    for (uint8_t i = 0; i < (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX; i++)
        if (t->m[i].id != 0u && iotdata_node_content_manifest_remaining_effective_m(t, &t->m[i], now_ms) == 0u) {
            /* WHICH CLOCK TOOK IT, counted apart. An offer that ran out of its own stated life is
               the protocol working; one swept for age alone is THIS NODE'S POLICY refusing to go on
               holding it, and an operator who shortened the broom needs to see the difference
               rather than infer it from a rising total. Asked of the offer's own figure, which is
               the one the broom narrowed. */
            if (!t->m[i].local && iotdata_node_content_manifest_remaining_m(&t->m[i], now_ms) != 0u)
                t->stat_swept++;
            else
                t->stat_expired++;
            if (t->m[i].local)
                _iotdata_node_content_manifest_sidecar_forget(c, t->m[i].id);
            t->m[i] = (iotdata_node_content_manifest_t){ 0 };
            gone++;
        }

    /* AFTER EXPIRY AND BEFORE THE TRIMS, and both halves of that are deliberate. Expiry first
       because a lapsed offer may be one of the duplicates and costs nothing to remove; the trims
       afterwards because collapsing packings frees rows, and every row freed here is one the trim
       does not have to take from somebody. See the reconcile for why it is in the tick at all. */
    gone += _iotdata_node_content_manifest_dup_reconcile(t, c, now_ms);

    /* TRIM TO THE CONFIGURED CAPS, which is the other half of making them configuration rather than
     * a build. The caps in the admission path decide what gets IN; without this, narrowing one on a
     * node that is already holding more than the new figure would do nothing at all until those
     * rows aged out on their own -- a node told to hold three would sit on eight, and the operator's
     * instruction would read as having been ignored. So the tick is where a cap catches up with a
     * table that predates it.
     *
     * THE SHARE FIRST, THEN THE TOTAL. Trimming the total first could take a row from an origin that
     * was within its share while leaving another over, which is the wrong row gone and the fault
     * still there.
     *
     * AND NEVER OUR OWN ROWS: `_evict` will not choose one, so a node whose own authored offers
     * exceed the cap keeps them and this loop stops. That is deliberate -- what we advertise is
     * withdrawn by withdrawing it, not by an operator narrowing a cap meant for other people's
     * offers. The break is what makes it terminate rather than spin. */
    const uint16_t rule = _IOTDATA_NODE_CONTENT_FULL_TRIM_RULE(t->policy.full);
    const uint8_t share = iotdata_node_content_offers_origin_max(t);
    for (uint8_t i = 0; i < (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX; i++) {
        if (t->m[i].id == 0u || t->m[i].local)
            continue;
        const uint16_t origin = (uint16_t)(t->m[i].id >> 12);
        for (;;) {
            uint8_t mine = 0u;
            for (uint8_t j = 0; j < (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX; j++)
                if (t->m[j].id != 0u && !t->m[j].local && (uint16_t)(t->m[j].id >> 12) == origin)
                    mine++;
            if (mine <= share || _iotdata_node_content_manifest_evict(t, c, origin, rule, now_ms) == NULL)
                break;
            gone++;
        }
    }
    const uint8_t total = iotdata_node_content_offers_max(t);
    while (iotdata_node_content_manifests_count(t) > total) {
        if (_iotdata_node_content_manifest_evict(t, c, 0u, rule, now_ms) == NULL)
            break;
        gone++;
    }
    return gone;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* THE WORDS, IN ONE PLACE, so four applications report an offer the same way -- and the caller
   supplies only the level, because only it knows whether an offer is worth a line on its box. */
static inline const char *iotdata_node_content_manifest_str(char *const out, const size_t size, const iotdata_node_content_manifest_t *const m, const uint32_t now_ms) {
    if (out == NULL || size == 0u)
        return "";
    if (m == NULL || m->id == 0u)
        return snprintf_inline(out, size, "no offer");
    const uint16_t left = iotdata_node_content_manifest_remaining_m(m, now_ms);
    char expiry[16];
    if (left == (uint16_t)IOTDATA_CONTENT_EXPIRY_INDEFINITE)
        (void)snprintf(expiry, sizeof(expiry), "indefinite");
    else
        (void)snprintf(expiry, sizeof(expiry), "%" PRIu16 "m", left);
    /* LOWERCASE IDS, AND THIS LINE IS WHY THE RULE IS WRITTEN DOWN. A content id is printed %06x in
       53 places across nine files -- every content control word, `content list`, the OTA lines, and
       the names the store gives its own files -- and until 2026-12-10 it was printed %06X in exactly
       one: here, the offer listing. One namespace printing two ways is the whole defect.
       `sig` goes with it: sig_id is itself a content id (content_id_is_valid validates it), not a
       station. STATION ids are a different namespace and stay uppercase (%04X, and 0x%03X in a
       record, per I.13); hashes stay uppercase WITH an 0x prefix, matching `content validate`.
       WHAT IT COST: the lab writes ids lowercase, shell matching is literal, and so an assertion
       that an id was ABSENT from this listing could not fail -- it passed with the offer present
       just as happily as without it. A test that reports ok while checking nothing is worse than
       one that fails, so the case is now uniform and not merely worked around in the matcher. */
    return snprintf_inline(out, size, "%06" PRIx32 " %" PRIu32 " bytes, %" PRIu32 " chunks, crc64 0x%016" PRIX64 ", enc %02" PRIX8 ", sig %06" PRIx32 ", gen %" PRIu8 ", %s, %s%s%s", m->id, m->size, iotdata_content_chunks_for(m->size),
                           m->hash, m->encoding, m->sig_id, m->generation, expiry, m->local ? "ours" : "heard", (m->name[0] != '\0') ? ", " : "", m->name);
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE STATUS TABLE -- what this node has, offered or held, as 13-byte rows
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// ONE TABLE OVER TWO SOURCES, because "what do you know about content" is one question. A row comes
// from the store, from the offers, or from both:
//
//   held, no offer      a file put there by cable or baked in. `chunks total` is 0, which is what
//                       the field documents 0 to mean, and is the honest answer: nothing has told
//                       this node how big that object is supposed to be.
//   offer, nothing held just heard about. The row is what a manager reads to see an advertisement
//                       landed -- which is the whole of the first bring-up step.
//   both                the ordinary case.
//
// IN ID ORDER, so the index a request asks for means the same thing twice running. The ids are
// gathered and sorted on each call rather than kept sorted, because the table is tiny and a
// rank-by-comparison walk is what the other tables in this tree already do.
// -----------------------------------------------------------------------------------------------------------------------------------------

/* IN ID ORDER, so that a POSITION means the same thing twice running -- which is the one property
   both this table's row index and §15's paging cursor need, and the only reason the ids are sorted
   at all. Insertion sort: n is at most a couple of dozen and this is read by a person or a manager,
   not by anything in a hurry. */
static inline void _iotdata_node_content_ids_sort(uint32_t *const ids, const uint8_t n) {
    for (uint8_t i = 1; i < n; i++) {
        const uint32_t v = ids[i];
        uint8_t j = i;
        while (j > 0 && ids[j - 1] > v) {
            ids[j] = ids[j - 1];
            j--;
        }
        ids[j] = v;
    }
}

static inline uint8_t _iotdata_node_content_table_gather(iotdata_node_content_t *const c, const iotdata_node_content_manifests_t *const t, uint32_t *const ids, const uint8_t cap) {
    uint8_t n = 0;
    uint32_t cursor = 0u, id = 0u, total = 0u, held = 0u;
    const char *owner = NULL;
    while (n < cap && iotdata_node_content_iterate(c, &cursor, &id, &total, &held, &owner))
        if (!iotdata_node_content_id_is_scratch(id)) /* a half-built file is nobody's business */
            ids[n++] = id;
    /* AND THE ID BEING TAKEN RIGHT NOW, which the walk above cannot see: an insert stages into a
       scratch file and renames on proof, so the store knows nothing of the real id until the
       checksum has agreed. Without this, a transfer with no manifest behind it -- a console
       insert -- is invisible in the one table that is supposed to say what a node is doing. */
    uint32_t rx_id = 0u;
    iotdata_node_content_insert_progress(c, &rx_id, NULL, NULL);
    if (n < cap && iotdata_node_content_insert_active(c) && iotdata_node_content_id_is_valid(rx_id)) {
        bool seen = false;
        for (uint8_t i = 0; i < n; i++)
            if (ids[i] == rx_id)
                seen = true;
        if (!seen)
            ids[n++] = rx_id;
    }
    if (t != NULL) {
        uint8_t mc = 0;
        const iotdata_node_content_manifest_t *m = NULL;
        while (n < cap && iotdata_node_content_manifest_iterate(t, &mc, &m)) {
            bool seen = false;
            for (uint8_t i = 0; i < n; i++)
                if (ids[i] == m->id)
                    seen = true;
            if (!seen)
                ids[n++] = m->id;
        }
    }
    _iotdata_node_content_ids_sort(ids, n);
    return n;
}

/* THE OFFERS TABLE ALONE, in the same id order, which is the MANIFESTS scope's gather (§15). Not
   the union above: an item a node holds with nothing describing it has no manifest to list, and
   listing its id with no description is the conflation the two scopes exist to undo. A manager
   that wants both asks twice, and the items scope's DESCRIBED bit says which ids are worth the
   second question. */
static inline uint8_t _iotdata_node_content_manifest_gather(const iotdata_node_content_manifests_t *const t, uint32_t *const ids, const uint8_t cap) {
    uint8_t n = 0, cursor = 0;
    const iotdata_node_content_manifest_t *m = NULL;
    while (n < cap && iotdata_node_content_manifest_iterate(t, &cursor, &m))
        ids[n++] = m->id;
    _iotdata_node_content_ids_sort(ids, n);
    return n;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE CONTENT INVENTORY -- the same two sources, as CONTENT's own answer (NOTES_CONTENT §15)
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// THE STORE IS ABSTRACT AND THE MANIFEST IS DESCRIPTIVE, which is the line that decides what goes
// in here. An entry says what is HERE -- an id, how big it is, how much of it arrived, what state
// it is in, when it last moved -- and ONE BIT saying whether a manifest describes it. It carries no
// name, no hash and no expiry, because none of those are facts about the bytes: they are somebody's
// statement ABOUT an id, and they are the manifests scope's answer.
//
// THERE USED TO BE A STATUS ROW doing this per object, unioning the same two sources inside a
// report that goes out on a CADENCE -- and there can be a lot of content, so a node's health
// report grew with its disk. It went on 2026-11-25, LAST of §15's four steps and deliberately so:
// `held` climbing was the only instrument that showed a transfer moving, so it could not be removed
// until this scope answered and until the volume summary below carried that progress in aggregate.
// What is left of STATUS's side is iotdata_node_content_summary(), at the end of this section.
// -----------------------------------------------------------------------------------------------------------------------------------------

/* Everything both sources know about one id. `size` prefers the STORE's number and falls back to
   the manifest's, which is the opposite of the status row below -- that one took its total strictly
   from the offer, so a file put here by cable reported a size of zero. The store knows how big a
   file it is holding, and saying so costs nothing. 0 still means NOBODY here knows. */
static inline void _iotdata_node_content_inventory_of(iotdata_node_content_t *const c, const iotdata_node_content_manifests_t *const t, const uint32_t id, iotdata_content_inventory_item_t *const e, const uint32_t now_ms) {
    const iotdata_node_content_manifest_t *const m = iotdata_node_content_manifest_find(t, id);
    uint32_t total = 0u, held = 0u;
    const bool holds = iotdata_node_content_stat(c, id, &total, &held);
    uint32_t rx_id = 0u, rx_have = 0u, rx_want = 0u;
    iotdata_node_content_insert_progress(c, &rx_id, &rx_have, &rx_want);
    const bool fetching = iotdata_node_content_insert_active(c) && rx_id == id;

    /* WHILE A TRANSFER RUNS THE BYTES ARE IN A SCRATCH FILE, not under this id -- an insert stages
       and renames on proof, so that a file at a real id is always one that passed its checksum.
       The store therefore reports nothing held for the id being fetched, and the progress has to be
       asked of the insert instead. The status row below learnt this the hard way: it read 0 held
       all the way through a transfer, which is the one number anybody watches. */
    e->id = id;
    e->held = fetching ? rx_have : (holds ? held : 0u);
    e->size = fetching ? rx_want : (holds ? total : ((m != NULL) ? m->size : 0u));

    e->state = (uint8_t)IOTDATA_CONTENT_STATE_CACHING;
    if (fetching)
        e->state = (uint8_t)IOTDATA_CONTENT_STATE_FETCHING;
    else if (holds && total > 0u && held == total)
        e->state = (uint8_t)IOTDATA_CONTENT_STATE_HOLDING;

    e->flags = (uint8_t)(((m != NULL) ? (uint8_t)IOTDATA_CONTENT_INVENTORY_FLAG_DESCRIBED : 0u) | ((t != NULL && t->persistent) ? (uint8_t)IOTDATA_CONTENT_INVENTORY_FLAG_PERSISTENT : 0u));

    /* SINCE THE LAST THING THAT MOVED, which is what makes a stall visible: a transfer's last
       write, or failing that the moment the offer was stated. A settled file has nothing to be
       stale about and reports 0. Signed, for iotdata_node_content_manifest_remaining_m()'s reason. */
    const int32_t since_ms = fetching ? (int32_t)(now_ms - c->rx.last_ms) : (m != NULL && e->state != (uint8_t)IOTDATA_CONTENT_STATE_HOLDING) ? (int32_t)(now_ms - m->stated_ms) : 0;
    const uint32_t since_s = (since_ms <= 0) ? 0u : ((uint32_t)since_ms / 1000u);
    e->since_s = (since_s > 0xFFFFu) ? 0xFFFFu : (uint16_t)since_s;
}

/* ONE MANIFEST AS A LISTING ENTRY: the row's own wire form, nested whole (§15). Three things it
   deliberately does that advertise() does not, and each is the difference between a listing and an
   offer:
 *
 *   NO GENERATION BUMP. The generation counts ORIGINATIONS and has four bits -- sixteen of them and
 *   it wraps onto a value relays still remember, after which the offer is deduped away. A node
 *   asked to list its manifests ten times would have spent ten of those on nobody's behalf.
 *   NO RESTAMP. `stated_ms` is when the offer was stated and `advertised_ms` is when it last went
 *   out; a listing is neither, and touching either would move an expiry a holder is counting on or
 *   silently reset the re-advertise floor.
 *   NO VERIFY, so no stale-drop. advertise() checks the bytes still match the description and drops
 *   the row if they do not, because it is about to tell somebody to come and fetch them. A listing
 *   is not that promise, and a row whose bytes have been replaced under it is a fact worth
 *   reporting rather than one to delete mid-answer -- the items scope will show the mismatch.
 *
 * THE EXPIRY IS WHAT IS LEFT, not what was stated: §13's form, and the only one that is true of a
 * snapshot. */
static inline size_t _iotdata_node_content_manifest_listing(const iotdata_node_content_manifest_t *const m, uint8_t *const buf, const size_t size, const uint32_t now_ms) {
    return _iotdata_node_content_manifest_wire(m, m->generation, iotdata_node_content_manifest_remaining_m(m, now_ms), buf, size);
}

/* The INVENTORY value for one CONTENT report: the shared header, then as many entries as fit.
 *
 * `sel`/`sellen` are the REQUEST's selection, `[scope][id:u24]*`. The scope picks the question and
 * the ENTRY SHAPE with it -- fixed 13-byte items, or whole nested manifest values -- and a scope
 * this build does not know is REFUSED rather than answered empty, because an empty answer to an
 * unknown question claims to have understood it.
 *
 * The ids are a SET, and naming none of them asks for everything. What comes back is the members
 * of that set this node knows about: AN ID THAT IS NOT HERE IS SIMPLY ABSENT FROM THE ANSWER,
 * which is the same vocabulary the unqualified question already uses -- an object not listed is an
 * object not held -- rather than a record saying "nothing". The answer's header says which of the
 * three selections it is answering (see the codec in iotdata_node.h), so a narrowed list cannot be
 * mistaken for a whole one.
 *
 * PAGING IS BY POSITION IN ID ORDER, and `cursor` is that position. The ids are gathered and sorted
 * on every call rather than kept sorted (the table is tiny), so a position means the same thing
 * twice running -- which is the property the status table below already relies on and the only one
 * paging needs. A node that gains an object mid-walk shifts later positions by one and a reader
 * sees one id twice or not at all; that is what PARTIAL's `id` is for, and a listing is re-asked
 * rather than reconciled.
 *
 * Returns the length written, or -1. An answer with NO entries is still an answer and still carries
 * its header -- a node holding nothing says so, which a manager cannot otherwise tell from a node
 * that never replied.
 */
static inline int iotdata_node_content_inventory_build(iotdata_node_content_t *const c, const iotdata_node_content_manifests_t *const t, uint8_t *const buf, const size_t size, const uint8_t *const sel, const uint8_t sellen,
                                                       iotdata_node_partial_t *const p, const uint32_t now_ms) {
    if (buf == NULL || size < (size_t)IOTDATA_CONTENT_HEADER_SIZE)
        return -1;
    /* THE SELECTION ARRIVES AS THE BYTES IT TRAVELLED AS -- `[scope][id:u24]*`, verbatim what the
       REQUEST carried after the subject -- and this is the only place that reads them. It used to
       be a (scope, one id) pair, which meant the gateway's node layer and the relay's each picked
       the id out of the string before calling, and a third reader would have had to agree with
       both. A set has no such room for disagreement: the string IS the selection. */
    const uint8_t scope = iotdata_content_inventory_select_scope(sel, sellen);
    const uint8_t named = iotdata_content_inventory_select_count(sel, sellen);
    /* A SCOPE THIS BUILD DOES NOT KNOW IS REFUSED, NOT ANSWERED EMPTY, and the distinction is the
       one that made the manifests scope refuse until it existed: an empty items answer means "I
       hold nothing" and an empty manifests answer means "I offer nothing", both facts -- but an
       empty answer to a question nobody here understood claims to have understood it. Refusing
       leaves a trace in stat_reports_failed instead. */
    if (scope >= (uint8_t)IOTDATA_NODE_CONTENT_SCOPE_COUNT)
        return -1;
    const bool manifests = (scope == (uint8_t)IOTDATA_NODE_CONTENT_SCOPE_MANIFESTS);
    if (iotdata_content_header_encode(buf, size, (uint8_t)IOTDATA_CONTENT_INVENTORY, scope, iotdata_content_inventory_select_header(sel, sellen)) == 0)
        return -1;

    uint32_t ids[IOTDATA_NODE_CONTENT_TABLE_MAX];
    const uint8_t n = manifests ? _iotdata_node_content_manifest_gather(t, ids, (uint8_t)IOTDATA_NODE_CONTENT_TABLE_MAX) : _iotdata_node_content_table_gather(c, t, ids, (uint8_t)IOTDATA_NODE_CONTENT_TABLE_MAX);
    uint8_t packed = 0;
    size_t at = (size_t)IOTDATA_CONTENT_HEADER_SIZE;
    uint32_t i = (p != NULL) ? p->cursor : 0u;
    /* NO CAPACITY ARITHMETIC IN THE LOOP, and that is what lets one loop serve both shapes: both
       packers REFUSE a short entry rather than clipping it, so "it did not fit" is a 0 return and
       the page ends there with `i` still pointing at the entry that did not go. A manifests entry
       has no fixed width to compute a capacity from in the first place. */
    /* THE PAGE ORDER IS THE GATHER'S, NOT THE ASKER'S, and that is what lets a set page at all: the
       cursor is an index into a gather that sorts, so the same question asked twice walks the same
       objects in the same order. A set is unordered anyway -- the order somebody typed three ids in
       is not information about them. */
    for (; i < (uint32_t)n; i++) {
        if (named > 0u && !iotdata_content_inventory_select_has(sel, sellen, ids[i]))
            continue;
        size_t w = 0;
        if (manifests) {
            /* The row, not the id: gather() handed out ids and only a row can be packed. It cannot
               be absent between the two -- nothing runs in between -- but a find() that returned
               NULL would otherwise be a null dereference, and skipping is the honest fallback. */
            const iotdata_node_content_manifest_t *const m = iotdata_node_content_manifest_find(t, ids[i]);
            if (m == NULL)
                continue;
            w = _iotdata_node_content_manifest_listing(m, &buf[at], size - at, now_ms);
        } else {
            iotdata_content_inventory_item_t e;
            _iotdata_node_content_inventory_of(c, t, ids[i], &e, now_ms);
            w = iotdata_content_inventory_item_encode(&buf[at], size - at, &e);
        }
        if (w == 0)
            break;
        at += w;
        packed++;
    }
    if (p != NULL) {
        p->cursor = i;
        p->chunk = packed;
        p->more = (i < (uint32_t)n);
        p->total = (uint8_t)(p->index + packed + (p->more ? 1u : 0u));
    }
    return (int)at;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE VOLUME -- STATUS's half of the same two sources (NOTES_CONTENT §15 step 4)
// -----------------------------------------------------------------------------------------------------------------------------------------

/* WHAT THIS NODE IS CARRYING, in a fixed handful of numbers that name no object.
 *
 * IT IS THE SUM OF THE ITEMS SCOPE, object for object, and not a second walk of the store and the
 * offers: _inventory_of() is the one place that decides what is true of an id, so the aggregate a
 * manager watches and the detail an operator asks for cannot disagree -- they are the same numbers,
 * added up differently. The status row this replaces was a second opinion, and it differed: it took
 * a size strictly from the OFFER, so a file put here by cable reported a size of nothing.
 *
 * THE POPULATION IS THE ITEMS SCOPE'S TOO -- the store, the offers, and the id being fetched right
 * now -- so `objects` is exactly how many entries `cont items` would list. That is the only
 * definition under which the summary and the listing are two views of ONE population, and it is
 * why an object nothing describes counts here as readily as an offer we hold nothing of.
 *
 * CHUNKS_WANTED THEREFORE COUNTS WORK OUTSTANDING, including an insert in flight that no manifest
 * advertised -- which the old row called "0 of 0" because its total was defined as the offer's.
 * In aggregate that convention would have hidden exactly the transfer somebody is watching.
 */
static inline void iotdata_node_content_summary(iotdata_node_content_t *const c, const iotdata_node_content_manifests_t *const t, iotdata_node_status_content_t *const out, const uint32_t now_ms) {
    if (out == NULL)
        return;
    *out = (iotdata_node_status_content_t){ 0 };
    /* PRESENT EVEN WHEN EMPTY. A node with a store and nothing in it reports zeros, because zero
       objects is a fact; the group is omitted only by a node that has no content module to ask,
       which is decided by whoever does or does not install this callback. */
    out->present = true;

    uint32_t ids[IOTDATA_NODE_CONTENT_TABLE_MAX];
    const uint8_t n = _iotdata_node_content_table_gather(c, t, ids, (uint8_t)IOTDATA_NODE_CONTENT_TABLE_MAX);
    uint32_t idle_total_s = 0u;
    for (uint8_t i = 0; i < n; i++) {
        iotdata_content_inventory_item_t e;
        _iotdata_node_content_inventory_of(c, t, ids[i], &e, now_ms);
        out->bytes_held += e.held;
        /* WHOLE CHUNKS, except that a complete object's final one counts even when it is short --
           the same rule the store's own have() applies, so a count here and a have() there cannot
           disagree about whether a chunk is present. */
        out->chunks_held += (e.size > 0u && e.held == e.size) ? iotdata_content_chunks_for(e.size) : (e.held / (uint32_t)IOTDATA_CONTENT_CHUNK_BYTES);
        out->chunks_wanted += iotdata_content_chunks_for(e.size);
        if (e.state == (uint8_t)IOTDATA_CONTENT_STATE_HOLDING)
            out->complete++;
        idle_total_s += e.since_s;
    }
    out->objects = n;
    /* THE MEAN, AND NOUGHT WHEN THERE IS NOTHING TO AVERAGE. A mean is the right reduction for the
       question this field answers -- "has this store gone quiet" -- because one object moving among
       twenty settled ones is not a store that is busy, and twenty stalled ones are not excused by
       one that is fresh. */
    out->idle_avg_s = (n > 0u) ? (idle_total_s / (uint32_t)n) : 0u;

    /* THE OFFERS TABLE'S OWN SIZE, which is a different question from the objects above and is the
       whole of what this summary says about descriptions: how many there are. What they SAY is the
       manifests scope's answer, and a count cannot be mistaken for one. */
    uint8_t cursor = 0;
    const iotdata_node_content_manifest_t *m = NULL;
    while (iotdata_node_content_manifest_iterate(t, &cursor, &m))
        out->manifests++;

    out->persistent = (t != NULL && t->persistent);
    /* "CANNOT SAY" AND "NOTHING LEFT" ARE DIFFERENT ANSWERS, and the accessor returns 0 for both --
       so the flag is decided by whether the backend has the call at all, and the number comes from
       the accessor so that its NULL rules stay in one place. */
    out->has_space = (c != NULL && c->backend != NULL && c->backend->space != NULL);
    out->space_free_bytes = iotdata_node_content_space(c);
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE DUPLICATE THAT CANNOT SILENTLY DIVERGE
//
// iotdata_node_config_content.h carries a COPY of the four defaults and of the table size, because
// it is a row-definition header with no includes and the applications expand its rows before this
// module is in scope -- see the long note beside the copies for why naming these constants from
// there broke the gateway's unit build. This is the one place that can see both sets, so this is
// where they are made to agree.
//
// GUARDED, AND THAT IS NOT A WEAKNESS. In a translation unit that has the config header the check
// runs; in one that does not, there is nothing to check. Every build in `make gates` has at least
// one of the former, so a number changed in one place and not the other fails the gate rather than
// shipping -- which is all the assertion is for.
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifdef IOTDATA_NODE_CONFIG_CONTENT_H
_Static_assert((unsigned)IOTDATA_NODE_CONFIG_CONTENT_OFFERS_LIMIT == (unsigned)IOTDATA_NODE_CONTENT_MANIFESTS_MAX,
               "the CONFIG row's upper bound is a copy of the table size: a build that changes IOTDATA_NODE_CONTENT_MANIFESTS_MAX must change IOTDATA_NODE_CONFIG_CONTENT_OFFERS_LIMIT with it, or an operator "
               "is offered rows this node does not have");
_Static_assert((unsigned)IOTDATA_NODE_CONFIG_CONTENT_OFFERS_MAX == (unsigned)IOTDATA_NODE_CONTENT_OFFERS_MAX, "the config default and the build default for the offer total are one number in two places");
_Static_assert((unsigned)IOTDATA_NODE_CONFIG_CONTENT_OFFERS_ORIGIN_PCT == (unsigned)IOTDATA_NODE_CONTENT_OFFERS_ORIGIN_PCT, "the config default and the build default for the per-station share are one number in two places");
_Static_assert((unsigned)IOTDATA_NODE_CONFIG_CONTENT_OFFERS_EXPIRE_M == (unsigned)IOTDATA_NODE_CONTENT_OFFERS_EXPIRE_M, "the config default and the build default for the age broom are one number in two places");
_Static_assert((unsigned)IOTDATA_NODE_CONFIG_CONTENT_OFFERS_FULL == (unsigned)IOTDATA_NODE_CONTENT_OFFERS_FULL,
               "the config default for the full policy is a NUMBER where the build default is three named flags: change either and this is what says so");
_Static_assert((unsigned)IOTDATA_NODE_CONFIG_CONTENT_OFFERS_DUP == (unsigned)IOTDATA_NODE_CONTENT_OFFERS_DUP, "the config default and the build default for the duplicate rule are one number in two places");
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_CONTENT_MANIFEST_H */
