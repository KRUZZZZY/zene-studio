/*
 * MixerStripTestParts2.h - the trailing slots of MixerStripTest, split out for the file-length ratchet
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

// Out-of-line definitions of the slots declared at the end of MixerStripTest (see
// MixerStripTest.cpp): included once after the class declaration, one definition each.

	//! A mismatched nodename child is still loaded by AutomatableModel when no matching sibling exists.
void MixerStripTest::nonFiniteMixerSettingsWithMismatchedNodeNameAreIgnored()
	{
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("mixer"));
		doc.appendChild(root);
		QDomElement master = doc.createElement(QStringLiteral("mixerchannel"));
		master.setAttribute(QStringLiteral("num"), 0);
		root.appendChild(master);
		QDomElement mixerChannel = doc.createElement(QStringLiteral("mixerchannel"));
		mixerChannel.setAttribute(QStringLiteral("num"), 1);
		QDomElement volume = doc.createElement(QStringLiteral("volume"));
		volume.setAttribute(QStringLiteral("nodename"), QStringLiteral("another-model"));
		volume.setAttribute(QStringLiteral("value"), QStringLiteral("nan"));
		mixerChannel.appendChild(volume);
		root.appendChild(mixerChannel);

		Engine::mixer()->loadSettings(root);

		QVERIFY(std::isfinite(channel(1)->m_volumeModel.value()));
		QCOMPARE(channel(1)->m_volumeModel.value(), 1.f);
	}

	//! A non-finite automation bend on a persisted model must not reach the value curve.
void MixerStripTest::nonFiniteMixerAutomationBendIsIgnored()
	{
		Mixer* mixer = Engine::mixer();
		AutomationClip* clip = AutomationClip::globalAutomationClip(&channel(1)->m_volumeModel);
		clip->clear();

		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("mixer"));
		doc.appendChild(root);
		QDomElement mixerChannel = doc.createElement(QStringLiteral("mixerchannel"));
		mixerChannel.setAttribute(QStringLiteral("num"), 1);
		QDomElement automation = doc.createElement(AutomationClip::classNodeName());
		QDomElement volume = doc.createElement(QStringLiteral("volume"));
		for (int pos : {0, 100})
		{
			QDomElement point = doc.createElement(QStringLiteral("time"));
			point.setAttribute(QStringLiteral("pos"), pos);
			point.setAttribute(QStringLiteral("value"), QStringLiteral("0.5"));
			point.setAttribute(QStringLiteral("outValue"), QStringLiteral("0.5"));
			point.setAttribute(QStringLiteral("inTan"), QStringLiteral("0"));
			point.setAttribute(QStringLiteral("outTan"), QStringLiteral("0"));
			point.setAttribute(QStringLiteral("curve"), 4);  // AutomationNode::Curve::Bend
			point.setAttribute(QStringLiteral("bend"), QStringLiteral("nan"));
			volume.appendChild(point);
		}
		automation.appendChild(volume);
		mixerChannel.appendChild(automation);
		root.appendChild(mixerChannel);

		mixer->loadSettings(root);

		AutomationClip* loadedClip = AutomationClip::globalAutomationClip(&channel(1)->m_volumeModel);
		QVERIFY(std::isfinite(loadedClip->valueAt(TimePos(50))));
		QVERIFY(std::isfinite(channel(1)->m_volumeModel.value()));
	}

	//! MX-027: 'all' names every channel but the master, so a mixer left with only its master
	//! names none - Unmute All / Clear Solo is then a successful no-op, not an error, and it
	//! records no undo step.
void MixerStripTest::unmuteAllWithOnlyTheMaster()
	{
		Engine::mixer()->clear();  // only the master channel is left
		QVERIFY(Engine::mixer()->numChannels() == 1);
		const int depthBefore = run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt();
		const ControlResult unmuted = run(QStringLiteral("mixer.set_many"), {{QStringLiteral("all"), true}, {QStringLiteral("muted"), false}});
		QVERIFY2(unmuted.ok, qPrintable(unmuted.errorMessage));
		QCOMPARE(unmuted.result.value(QStringLiteral("count")).toInt(), 0);
		QCOMPARE(run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt(), depthBefore);
	}

	//! cluster new-p21-143: removing an effect takes it off its chain (effectChain() is nullptr and the chain no
	//! longer lists it); appending it to another chain then attaches it to that chain only.
void MixerStripTest::removedEffectIsDetachedFromItsChain()
	{
		EffectChain chain{nullptr};
		EffectChain next{nullptr};
		auto* effect = new partd::FixedGainEffect(&chain, 1.f, 1.f);
		chain.appendEffect(effect);
		chain.removeEffect(effect);
		QVERIFY2(effect->effectChain() == nullptr, "a removed effect still names the chain it was taken off");
		QVERIFY(chain.effects().empty());
		next.appendEffect(effect);
		QCOMPARE(effect->effectChain(), &next);
		next.removeEffect(effect);
		delete effect;
	}

	//! cluster new-p21-143: removing an effect from a chain that does not hold it changes nothing; the owner keeps it.
void MixerStripTest::removeFromWrongChainLeavesOwnerIntact()
	{
		EffectChain owner{nullptr};
		EffectChain other{nullptr};
		auto* effect = new partd::FixedGainEffect(&owner, 1.f, 1.f);
		owner.appendEffect(effect);
		other.removeEffect(effect);
		QCOMPARE(effect->effectChain(), &owner);
		owner.removeEffect(effect);
		delete effect;
	}
