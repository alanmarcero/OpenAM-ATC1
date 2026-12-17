/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#pragma once

#include "../src/Atc1Params.h"

#include <array>
#include <cstddef>
#include <cstdio>
#include <string>

namespace atc1 {

// Factory patch names from the 1996 Studio Electronics ATC-1 Manual (p. 24-26;
// bracketed #98-107 Pulsar Series numbered 1-10, minor print typos/spacing normalized).
inline std::string factoryPatchName(int bankIdx, int slotIdx) {
    static constexpr const char* kBank1Mini[128] = {
        "Yeah", "Tongue Depressant", "Guide Vocal", "I Spilled",
        "Dig Dig Dig", "Analogia", "Black Bubble", "Brownout",
        "Decision '96", "Cavaliering", "Beautiful Dreamer", "Proper Hours",
        "Dependence Day", "Deconzo's Garden", "G.J. Rack The House", "Warren's Report",
        "Closet Quarrel", "No Barkin' Doggie", "Used Tubes", "Nasty Tubes",
        "Wood Den", "Hurry Home", "Hurry Home #2", "Dependable Scandal",
        "Persistence", "Crafty Tool", "The Other Marc", "Sample & Hold Me",
        "Crandle Cradle", "Crandle Cradle #2", "Bottom Line", "Release Him!",
        "Standing Room Only", "Permanent Buss", "Supple Movement", "Belly-Button",
        "Little John", "Dark Corridor", "Sine Here", "Sticky #9",
        "Immortal Clav", "Immortal Clav #2", "Immortal Clav #3", "The Other Ambrose",
        "Psyche Check", "Sweet Solitude", "Dialogo", "Easy Choice",
        "Easy Choice #2", "Long Reply", "Sisiphus' Burden", "Le Bottommy",
        "Spongi", "Resonance Flavor", "Thoughtful Time", "Mibo",
        "Regal Snaps", "Locke Heed", "Prodigal Son", "They're Back",
        "Yeah We're Back", "B.W. Yo-yo", "Jacob's Ladder", "Neighbor Girl",
        "The Older Sister", "The Mommy", "Cross Mod", "Glad You Did",
        "Keith's Idea", "Keith's Idea #2", "Emily", "Whippoorwill",
        "Reluctant Kitten", "Mode 3", "Darker Sierra's", "82 & Cloudy",
        "Over-Classed", "Fine Brandy", "Fine Brandy #2", "Synthetic Reality",
        "Do U Know Me?", "Mystery Set", "Preternatural Funk", "Preternatural Funk #2",
        "Sky Blue", "Marin", "Apple Shade", "Nozlar",
        "Andromeda's Train", "Without Recourse", "J.D. Freedom 1", "J.D. Freedom 2",
        "J.D. Freedom 3", "Stevie's Crunch", "Too There", "Too There Too",
        "Bandonthe...", "Pulsar Series 1", "Pulsar Series 2", "Pulsar Series 3",
        "Pulsar Series 4", "Pulsar Series 5", "Pulsar Series 6", "Pulsar Series 7",
        "Pulsar Series 8", "Pulsar Series 9", "Pulsar Series 10", "Cygnus Cried",
        "Phadra's Daughter", "Water Toaster", "What's Left", "T. Care My Peeps",
        "Wonariahowa", "Black Helicopters", "Ridelin Mess", "Floyd Port",
        "Vearhovin's Seminar", "Roswell Trash", "Thorey's Timp", "Thorey's Timp 2",
        "Revelation Worm", "Synthclap", "Synthclap 2", "Synthclap 3",
        "With His Saints", "Deiter's Monkey", "Voltair's Lair", "Cerberes' Welcome"
    };

    static constexpr const char* kBank2Sem[128] = {
        "London Monster", "London Monster 2", "London Monster 3", "Pleasure Shock",
        "Sand Tracing", "Phat Formula", "Barren Von Mortal", "Smoothery",
        "Smootherize", "Ad Mysterium", "Sample & Mold", "Rhythm Swept",
        "Sinestre", "Dream Drop-off", "Eternal Time", "Torn Planet",
        "All One Bass", "All One Bass 2", "Sneekin' Steps", "Psychofurious",
        "Psychocurious", "Careful Selection", "Perfect 4 E-7", "All That Phat",
        "All That Phat 2", "Classy Overbite", "In The Key Of Nate", "Sullenor",
        "Sullenest", "Subtle Teas", "No More Honey", "Last Day",
        "Wangrier", "Tradition of The F.", "Elevated Pulse", "Roomshaker",
        "Roomshaker 2", "Surprisingly Strong", "Meedlemose", "Decent Guy",
        "Daily Delay", "Delay Of Game", "Ask Patrick", "No Brushes",
        "Warmesque", "Pleasant Rise", "Pleasant Rise 2", "Thud Character",
        "12 DB Stevie 2", "12 DB Stevie 3", "Imperkanant", "Mod Wah Me",
        "Ultimatum", "Just Ask Her", "One Later", "Pointy Tub",
        "Soldupulted", "There Truth", "Seldom Seen", "All Waves",
        "All Waves 2", "Le Bottomy", "Greg's Basic", "Life's Been Good",
        "Slapdragon", "Without Question", "Classic Z.", "Classic Z. 2",
        "Droney", "Stunned Phasor", "Stunned Phasor 2", "Stunned Phasor 3",
        "Still Useful In...", "Still Useful In... 2", "Ironic", "Sitar Effect",
        "Sitar Effect 2", "Requiring Thought", "Intervalley", "Legendary High's",
        "Old Schoolin'", "Neumanic", "Worm Colour", "Worm Colour 2",
        "Worm Colour 3", "Worm Colour 4", "Elka Times", "Elka Times 2",
        "Muted Reaction", "Tricky Mix", "Not To Tight", "Ty Fry",
        "Playful Mood", "Playful Mood 2", "Residue", "The 80's & After T.",
        "Vibrathon", "CS-80 Alert", "X-mod Files", "X-mod Files 2",
        "X-mod Files 3", "X-mod Files 4", "X-mod Files 5", "Friendly Pulsar",
        "Friendly Pulsar 2", "Friendly Pulsar 3", "More Of It", "More Of It 2",
        "More Of It 3", "Humpti", "Humpti 2", "Angziote",
        "Aww", "Oh Well/No", "Eeeooww", "Look At It",
        "All Yours", "No Tickles!", "Personal Trainers", "O.K. Echo",
        "O.K. Echo 2", "O.K. Echo 3", "Percy", "Percy 2",
        "Wider One", "Moley", "Quiet Error", "No Major Changes"
    };

    static constexpr const char* kBank3Tb303[128] = {
        "Baselined", "Pulsing", "Old Filtered", "I Saw You",
        "Self Addressed Env.", "Rumble in the Box", "Secondhand Circuit", "Silver Lining",
        "Twiddler on the Roof", "My Cup Runneth Over", "Bubbleviscious", "To 3 Or Not 0 3",
        "Cheese Grater", "Spring Time", "Modulator Receptacle", "Non Rezidence",
        "Round About", "Muffled Silence", "Face of the Deep", "Fever Pitch",
        "Canned Analog", "Cosmic Love Joy", "Filter Cleaner", "Warm Welcome",
        "Chunky Style", "System Optimum", "West Swell", "Positive Vorticity",
        "Quest", "Ruptured Vessel", "Synchro Thinchro", "Terminal Velocity",
        "Pool Acid", "Tripping Over Cans", "System Reclusive", "Deceptively Quiet",
        "Mumble Abode", "Circular Logic", "Systematizer", "Turn Off the Ringer",
        "Dead Ringer", "Ionosphere", "Strings with Rings", "End of the Age",
        "Underground Railroad", "Entropy", "In the Beginning...", "Juggernaut",
        "Cyclone", "Inflow Jet", "Suspense", "AXXE",
        "Phase Synced", "Synth Punch", "Electron Discharge", "Cutoff Joy",
        "Push the Envelope", "Bouncer", "Rez Rider", "Freestyle",
        "Too Bad", "Hard Move", "Silver Box Chorus", "Slow Beater",
        "150 Ways", "Plead the 5th", "The 5th Day", "Level 5",
        "Hesitant 5th Grader", "Quintuplets", "Day of Rest", "Sequence Trigger",
        "Skip Away", "LFOllower", "7 days", "Tune Me In",
        "Orderly Chaos", "Mesocyclone", "Smoking Circuit Board", "Cross My Heart",
        "Nasal Academy", "Pick Up Your Cross", "Falling Far", "Risen",
        "Defcon 1", "Synth Valley", "Flutterbox", "Dark House",
        "Analog Sequencer", "Slightly Wavering", "8 Steps", "4th of July",
        "Harmonius", "Locked In", "Fast Forward in Paris", "Emerson's Overture",
        "Fickle Sync", "Over Driven", "Forced Cycle", "Synced Arpeggiation",
        "Descending Wave", "Data Processor", "Risk Factor", "Distant Thunder",
        "Horizon", "Drop Kick", "Rez Kick", "Rotterbam",
        "Noise Snare", "Flat Snare", "Rise and Fall", "Pitch Dropper",
        "Wump Bass", "Touchy 808", "Sine of the Times", "Hollow Ring",
        "Full Modulation", "Skillet Bell", "Non Listener", "Transceiver",
        "Tower of Babel", "Can't Beat It", "Saw that Bass", "Funkaswellic",
        "Wheel and Deal", "Could It Be", "Klaus", "Slide and Abide"
    };

    if (slotIdx < 0 || slotIdx >= 128) return "Init Patch";
    if (bankIdx == 0) return kBank1Mini[slotIdx];
    if (bankIdx == 1) return kBank2Sem[slotIdx];
    if (bankIdx == 2) return kBank3Tb303[slotIdx];

    char buf[32]{};
    std::snprintf(buf, sizeof(buf), kTrademarkFree ? "Bank 4 Patch #%03d" : "2600 Patch #%03d", 385 + slotIdx);
    return std::string(buf);
}

} // namespace atc1
