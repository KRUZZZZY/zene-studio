/*
 * Plugin.cpp - implementation of plugin-class including plugin-loader
 *
 * Copyright (c) 2005-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include "Plugin.h"
#include "CrashReporter.h"
#include "CrashReporterModules.h"
#include "PluginLoadPolicy.h"

// qWarning() << ... below needs the complete QDebug; <QtGlobal> only forward-declares
// the class, and Qt5's widget headers do not drag it in (see
// docs/QDEBUG-CLASS-AND-MIME-RENAME.md).
#include <QDebug>
#include <QDomElement>
#include <QLibrary>
#include <QMessageBox>

#include "embed.h"
#include "Engine.h"
#include "UnattendedRun.h"
#include "GuiApplication.h"
#include "DummyPlugin.h"
#include "SafeStart.h"
#include "AutomatableModel.h"
#include "Song.h"
#include "PluginFactory.h"

namespace lmms
{


static PixmapLoader dummyLoader;

static Plugin::Descriptor dummyPluginDescriptor =
{
	"dummy",
	"dummy",
	QT_TRANSLATE_NOOP( "PluginBrowser", "no description" ),
	"Tobias Doerffel <tobydox/at/users.sf.net>",
	0x0100,
	Plugin::Type::Undefined,
	&dummyLoader,
	nullptr
} ;




Plugin::Plugin(const Descriptor * descriptor, Model * parent, const
		Descriptor::SubPluginFeatures::Key* key) :
	Model(parent),
	JournallingObject(),
	m_descriptor(descriptor),
	m_key(key ? *key : Descriptor::SubPluginFeatures::Key(m_descriptor))
{
	if( m_descriptor == nullptr )
	{
		m_descriptor = &dummyPluginDescriptor;
	}
}




template<class T>
T use_this_or(T this_param, T or_param)
{
	return this_param ? this_param : or_param;
}




QString use_this_or(QString this_param, QString or_param)
{
	return this_param.isNull() ? or_param : this_param;
}




QString Plugin::displayName() const
{
	return Model::displayName().isEmpty() // currently always empty
		? (m_descriptor->subPluginFeatures && m_key.isValid())
			// get from sub plugin
			? m_key.displayName()
			// get from plugin
			: m_descriptor->displayName
		: Model::displayName();
}




const PixmapLoader* Plugin::logo() const
{
	return (m_descriptor->subPluginFeatures && m_key.isValid())
		? m_key.logo()
		: m_descriptor->logo;
}




QString Plugin::Descriptor::SubPluginFeatures::Key::additionalFileExtensions() const
{
	Q_ASSERT(isValid());
	return desc->subPluginFeatures
		// get from sub plugin
		? desc->subPluginFeatures->additionalFileExtensions(*this)
		// no sub plugin, so no *additional* file extensions
		: QString();
}




QString Plugin::Descriptor::SubPluginFeatures::Key::displayName() const
{
	Q_ASSERT(isValid());
	return desc->subPluginFeatures
		// get from sub plugin
		? use_this_or(desc->subPluginFeatures->displayName(*this),
			QString::fromUtf8(desc->displayName))
		// get from plugin
		: desc->displayName;
}




const PixmapLoader* Plugin::Descriptor::SubPluginFeatures::Key::logo() const
{
	Q_ASSERT(isValid());
	return desc->subPluginFeatures
		? use_this_or(desc->subPluginFeatures->logo(*this), desc->logo)
		: desc->logo;
}




QString Plugin::Descriptor::SubPluginFeatures::Key::description() const
{
	Q_ASSERT(isValid());
	return desc->subPluginFeatures
		? use_this_or(desc->subPluginFeatures->description(*this),
			QString::fromUtf8(desc->description))
		: desc->description;
}




void Plugin::loadFile( const QString & )
{
}




bool Plugin::openNativeEditor( QString* error )
{
	if( error != nullptr ) { *error = QStringLiteral( "this plug-in has no editor of its own" ); }
	return false;
}




AutomatableModel * Plugin::childModel( const QString & )
{
	static FloatModel fm;
	return &fm;
}



Plugin * Plugin::instantiateWithKey(const QString& pluginName, Model * parent,
				const Descriptor::SubPluginFeatures::Key *key,
				bool keyFromDnd)
{
	if(keyFromDnd)
		Q_ASSERT(!key);
	const Descriptor::SubPluginFeatures::Key *keyPtr = keyFromDnd
		? static_cast<Plugin::Descriptor::SubPluginFeatures::Key*>(Engine::pickDndPluginKey())
		: key;
	const PluginFactory::PluginInfo& pi = getPluginFactory()->pluginInfo(pluginName.toUtf8());
	if(keyPtr)
	{
		// descriptor is not yet set when loading - set it now
		Descriptor::SubPluginFeatures::Key keyCopy = *keyPtr;
		keyCopy.desc = pi.descriptor;
		return Plugin::instantiate(pluginName, parent, &keyCopy);
	}
	else
		return Plugin::instantiate(pluginName, parent,
			// the keys are never touched anywhere
			const_cast<Descriptor::SubPluginFeatures::Key *>(keyPtr));
}




Plugin * Plugin::instantiate(const QString& pluginName, Model * parent,
								void *data)
{
	const PluginFactory::PluginInfo& pi = getPluginFactory()->pluginInfo(pluginName.toUtf8());

	// Safe-start mode (docs/FEATURE-LIST-0.3.0.md row 77, board task #666): after
	// an abnormal exit the next session loads with third-party plugin INSTANCES
	// skipped, so a plugin that killed the previous run cannot kill this one
	// before the project is up. This is the single funnel every instrument,
	// effect, tool, import filter and exporter is created through, so "skipped"
	// cannot mean one thing for a track and another for an effect. The predicate
	// is false unless a crash marker was found at launch (include/SafeStart.h),
	// so a normal session's behaviour is unchanged - and a plugin that resolved
	// to no file at all (pi.isNull(), below) is not third-party, because it is
	// the missing-plugin case this function already handles.
	const QString pluginFile = pi.file.absoluteFilePath();
	if (lmms::safestart::shouldSkipPluginInstance(pluginName.toStdString(),
			pluginFile.toStdString()))
	{
		lmms::safestart::noteSkippedInstance(pluginName.toStdString(),
			pluginFile.toStdString(),
			QStringLiteral("safe-start mode: third-party plugin instance skipped because the previous "
				"session did not exit cleanly").toStdString());
		qWarning() << "Safe-start mode: skipping the third-party plugin" << pluginName
			<< "from" << pluginFile
			<< "- the previous session did not exit cleanly. Restart normally"
			<< "(safestart.acknowledge) to load it again.";
		return new DummyPlugin();
	}

	Plugin* inst;
	const bool loadingProject = Engine::getSong() != nullptr && Engine::getSong()->isLoadingProject();
	if( pi.isNull() )
	{
		// An agent instance (--control-socket) cannot answer a modal, and a
		// project that references a missing plugin loads with it (task #625):
		// the reason goes to stderr, where a headless operator reads it.
		// 0.5.0 Q050-018: while a project loads the box is NOT raised per plug-in - one non-modal notice lists
		// every placeholder when the load ends (MainWindow), and project.open's reply carries the same list.
		if (pluginload::shouldShowFailureDialog(gui::getGUI() != nullptr, lmms::isUnattendedRun(), loadingProject))
		{
			QMessageBox::information( nullptr,
				tr( "Plugin not found" ),
				tr( "The plugin \"%1\" wasn't found or could not be loaded!\nReason: \"%2\"" ).
						arg( pluginName ).arg( getPluginFactory()->errorString(pluginName) ),
				QMessageBox::Ok | QMessageBox::Default );
		}
		else
		{
			qWarning() << tr( "The plugin \"%1\" wasn't found or could not be loaded! Reason: \"%2\"" ).
					arg( pluginName ).arg( getPluginFactory()->errorString(pluginName) );
		}
		inst = new DummyPlugin();
	}
	else
	{
		auto instantiationHook = reinterpret_cast<InstantiationHook>(pi.library->resolve("lmms_plugin_main"));
		if (instantiationHook)
		{
			// Named in the safe-start marker while the plugin's own code runs
			// (Q050-049); a death in here is attributed to this module.
			const lmms::safestart::ActivePluginScope activePlugin("instantiate",
				pluginName.toStdString(), pluginFile.toStdString(), "lmms-module");
			inst = instantiationHook(parent, data);
			if(!inst) {
				inst = new DummyPlugin();
			}
		}
		else
		{
			if (pluginload::shouldShowFailureDialog(gui::getGUI() != nullptr, lmms::isUnattendedRun(), loadingProject))
			{
				QMessageBox::information( nullptr,
					tr( "Error while loading plugin" ),
					tr( "Failed to load plugin \"%1\"!").arg( pluginName ),
					QMessageBox::Ok | QMessageBox::Default );
			}
			else
			{
				qWarning() << tr( "Failed to load plugin \"%1\"!" ).arg( pluginName );
			}
			inst = new DummyPlugin();
		}
	}

	// The factory's scan results are replaceable, but this object's vtable and
	// destructor live in the plugin module. Keep its QLibrary alive through the
	// derived destructor, even if a later rescan drops the PluginInfo.
	inst->m_library = pi.library;
	// The plug-in's code is mapped now; a crash report names the modules that were
	// loaded when it was written, so refresh the table the handler reads. Not an
	// audio-thread call: instantiation happens on the GUI/control side.
	if( crashreporter::isInstalled() ) { crashreporter::recordLoadedModules(); }
	return inst;
}




void Plugin::collectErrorForUI( QString errMsg )
{
	Engine::getSong()->collectError( errMsg );
}




gui::PluginView * Plugin::createView( QWidget * parent )
{
	gui::PluginView * pv = instantiateView( parent );
	if( pv != nullptr )
	{
		pv->setModel( this );
	}
	return pv;
}




Plugin::Descriptor::SubPluginFeatures::Key::Key( const QDomElement & key ) :
	desc( nullptr ),
	name( key.attribute( "key" ) ),
	attributes()
{
	QDomNodeList l = key.elementsByTagName( "attribute" );
	for( int i = 0; !l.item( i ).isNull(); ++i )
	{
		QDomElement e = l.item( i ).toElement();
		attributes[e.attribute( "name" )] = e.attribute( "value" );
	}
		
}




QDomElement Plugin::Descriptor::SubPluginFeatures::Key::saveXML(
						QDomDocument & doc ) const
{
	QDomElement e = doc.createElement( "key" );
	for( AttributeMap::ConstIterator it = attributes.begin(); 
		it != attributes.end(); ++it )
	{
		QDomElement a = doc.createElement( "attribute" );
		a.setAttribute( "name", it.key() );
		a.setAttribute( "value", it.value() );
		e.appendChild( a );
	}
	return e;
}



} // namespace lmms
