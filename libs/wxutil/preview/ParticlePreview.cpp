#include "ParticlePreview.h"

#include "ui/ieventmanager.h"
#include "scene/EntityNode.h"
#include "ieclass.h"
#include "iparticles.h"
#include "iparticlestage.h"
#include "i18n.h"

#include "scene/Node.h"
#include "scene/BasicRootNode.h"

#include "wxutil/dialog/MessageBox.h"

#include "../Bitmap.h"

#include <algorithm>
#include <fmt/format.h>
#include "string/predicate.h"
#include "registry/registry.h" // Code Modification - Engine Preview

namespace wxutil
{

namespace
{
    const char* const FUNC_EMITTER_CLASS = "func_emitter";

	enum ToolItems
	{
		TOOL_SHOW_AXES = 100,
		TOOL_SHOW_WIREFRAME,
		TOOL_REFRESH,
		TOOL_AUTO_LOOP,
		TOOL_ENGINE // Code Modification - Engine Preview
	};

    // Code Modification - Engine Preview
    const char* const RKEY_USE_ENGINE = "user/ui/particlePreview/useEngine";

    // Pictures of the same moment that are asked for when the time stands still. The engine blends
    // several frames into one, so the first ones after a change are not as good as the last.
    constexpr int STILL_PICTURES = 8;

    // msec. A slow computer shows the effect in slow motion, because smoke needs small steps.
    constexpr std::size_t MAX_STEP = 50;
    // End of Code Modification - Engine Preview
}

// Construct the widgets

ParticlePreview::ParticlePreview(wxWindow* parent) :
	RenderPreview(parent, true)
{
    // Add one additional toolbar for particle-related stuff
	wxToolBar* toolbar = new wxToolBar(_mainPanel, wxID_ANY);
	toolbar->SetToolBitmapSize(wxSize(24, 24));

	_showAxesButton = toolbar->AddCheckTool(TOOL_SHOW_AXES, "",
		wxutil::GetLocalBitmap("axes.png", wxART_TOOLBAR));
	_showAxesButton->SetShortHelp(_("Show coordinate axes"));
	toolbar->Connect(_showAxesButton->GetId(), wxEVT_TOOL,
		wxCommandEventHandler(ParticlePreview::onToolItemClickRefresh), NULL, this);

	_showWireFrameButton = toolbar->AddCheckTool(TOOL_SHOW_WIREFRAME, "",
		wxutil::GetLocalBitmap("wireframe.png", wxART_TOOLBAR));
	_showWireFrameButton->SetShortHelp(_("Show wireframe"));
	toolbar->Connect(_showWireFrameButton->GetId(), wxEVT_TOOL,
		wxCommandEventHandler(ParticlePreview::onToolItemClickRefresh), NULL, this);

	_automaticLoopButton = toolbar->AddCheckTool(TOOL_AUTO_LOOP, _("Auto Loop"),
		wxutil::GetLocalBitmap("loop.png", wxART_TOOLBAR));
	_automaticLoopButton->SetShortHelp(_("Auto Loop"));

	_reloadButton = toolbar->AddTool(TOOL_REFRESH, "",
		wxutil::GetLocalBitmap("refresh.png", wxART_TOOLBAR));
    _reloadButton->SetShortHelp(_("Reload Particle Defs"));
    IEventPtr ev = GlobalEventManager().findEvent("ReloadDecls");
	ev->connectToolItem(_reloadButton);

    // Code Modification - Engine Preview
    if (module::GlobalModuleRegistry().moduleExists(MODULE_ENGINEPREVIEW) && GlobalEnginePreview().isSupported())
    {
        _engineButton = toolbar->AddCheckTool(TOOL_ENGINE, "", wxutil::GetLocalBitmap("sr_icon_fire.png", wxART_TOOLBAR));
        _engineButton->SetShortHelp(_("Let the game draw the effect, with real smoke and fire"));
        toolbar->Bind(wxEVT_TOOL, &ParticlePreview::onEngineButton, this, TOOL_ENGINE);
        GlobalEnginePreview().attach(*this);
    }
    // End of Code Modification - Engine Preview

	toolbar->Realize();

    // Code Modification - Engine Preview: on, unless it was switched off
    if (_engineButton)
    {
        toolbar->ToggleTool(TOOL_ENGINE, registry::getValue<bool>(RKEY_USE_ENGINE, true));
    }
    // End of Code Modification - Engine Preview

    addToolbar(toolbar);
}

ParticlePreview::~ParticlePreview()
{
	IEventPtr ev = GlobalEventManager().findEvent("ReloadDecls");
	ev->disconnectToolItem(_reloadButton);

    // Code Modification - Engine Preview
    _particleChanged.disconnect();
    if (_engineButton)
    {
        GlobalEnginePreview().detach(*this);
    }
    // End of Code Modification - Engine Preview
}

wxWindow* ParticlePreview::GetPreviewWidget()
{
    return _mainPanel;
}

void ParticlePreview::ClearPreview()
{
    SetPreviewDeclName({});
}

void ParticlePreview::SetPreviewDeclName(const std::string& declName)
{
    std::string nameClean = declName;

    if (string::ends_with(nameClean, ".prt"))
    {
        nameClean = nameClean.substr(0, nameClean.length() - 4);
    }

    // If the model name is empty, release the model
    if (nameClean.empty())
    {
        if (_particleNode)
        {
            _entity->removeChildNode(_particleNode);
        }

        _particleNode.reset();
        _particleChanged.disconnect(); // Code Modification - Engine Preview
        _lastParticle = "";
        stopPlayback();
        return;
    }

    // Set up the scene
    if (!_entity)
    {
        setupSceneGraph();
    }

	if (!_entity) return; // FUNC_EMITTER_CLASS not found

    if (_particleNode)
    {
        _entity->removeChildNode(_particleNode);
    }

    // Construct the particle emitter node
    _particleNode = GlobalParticlesManager().createParticleNode(nameClean);

    // Code Modification - Engine Preview: show edits while the playback is paused, too
    _particleChanged.disconnect();
    if (_particleNode)
    {
        _particleChanged = _particleNode->getParticle()->getParticleDef()->signal_changed().connect(
            sigc::mem_fun(this, &ParticlePreview::queueDraw));
    }
    // End of Code Modification - Engine Preview

    if (_particleNode && _lastParticle != nameClean)
    {
        _entity->addChildNode(_particleNode);

        // Reset preview time
        stopPlayback();

        // Call update(0) once to enable the bounds calculation
        _particleNode->getParticle()->update(_modelView, _particleNode->localToWorld(), _entity->getRenderEntity());

        // Reset the model rotation
        resetModelRotation();

        // Use particle AABB to adjust camera distance
        const AABB& particleBounds = _particleNode->getParticle()->getBounds();

        if (particleBounds.isValid())
        {
            // Reset the default view, facing down to the model from diagonally above the bounding box
            double distance = particleBounds.getRadius() * 2.0f;

            setViewOrigin(Vector3(1, 1, 1) * distance);
        }
        else
        {
            // Bounds not valid, fall back to default
            setViewOrigin(Vector3(1, 1, 1) * 40.0f);
        }

        setViewAngles(Vector3(34, 135, 0));

        _lastParticle = nameClean;
        // Code Modification - Engine Preview: don't show the previous effect any longer
        _enginePicture = {};
        _engineRequest = {};
        // End of Code Modification - Engine Preview

        // Start playback when switching particles
        startPlayback();
    }

    // Redraw
    queueDraw();
}

void ParticlePreview::setupSceneGraph()
{
	try
	{
        _rootNode = std::make_shared<scene::BasicRootNode>();

		_entity = GlobalEntityModule().createEntity(
			GlobalEntityClassManager().findClass(FUNC_EMITTER_CLASS));

        _rootNode->addChildNode(_entity);

		_entity->enable(scene::Node::eHidden);

		// This entity is acting as our root node in the scene
        getScene()->setRoot(_rootNode);
	}
	catch (std::runtime_error&)
	{
		wxutil::Messagebox::ShowError(fmt::format(_("Unable to setup the preview,\n"
			"could not find the entity class {0}"), FUNC_EMITTER_CLASS));
	}
}

AABB ParticlePreview::getSceneBounds()
{
    if (!_particleNode)
    {
        return RenderPreview::getSceneBounds();
    }

    return _particleNode->getParticle()->getBounds();
}

Vector3 ParticlePreview::getGridOrigin()
{
    return Vector3(0, 0, 0);
}

bool ParticlePreview::onPreRender()
{
    return _particleNode != NULL;
}

void ParticlePreview::onPostRender()
{
	if (_showWireFrameButton->IsToggled())
    {
        renderWireFrame();
    }

    // Draw coordinate axes for better orientation
    if (_showAxesButton->IsToggled())
    {
        drawAxes();
    }

    const particles::IParticleDef::Ptr& def = _particleNode->getParticle()->getParticleDef();

    // Calculate the total time of the particles
    std::size_t totalTimeMsec = 0;

    for (std::size_t i = 0; i < def->getNumStages(); ++i)
    {
        const auto& stage = def->getStage(i);

        // For ever-repeating stages, set stuff to INT_MAX and break
        if (stage->getCycles() == 0)
        {
            totalTimeMsec = INT_MAX;
            break;
        }

        totalTimeMsec += static_cast<int>(stage->getCycleMsec() * stage->getCycles());
    }

    // Update the sensitivity of the auto-loop button
    if (totalTimeMsec < INT_MAX)
    {
		_automaticLoopButton->GetToolBar()->EnableTool(TOOL_AUTO_LOOP, true);

        // Auto-Loop is possible, check if we should reset the time
		if (_automaticLoopButton->IsToggled() && _renderSystem->getTime() > totalTimeMsec)
        {
            _renderSystem->setTime(0);
        }
    }
    else
    {
		_automaticLoopButton->GetToolBar()->EnableTool(TOOL_AUTO_LOOP, false);
    }
}

void ParticlePreview::onModelRotationChanged()
{
    if (_entity)
    {
        // Update the model rotation on the entity
        std::ostringstream value;
        value << _modelRotation.xx() << ' '
            << _modelRotation.xy() << ' '
            << _modelRotation.xz() << ' '
            << _modelRotation.yx() << ' '
            << _modelRotation.yy() << ' '
            << _modelRotation.yz() << ' '
            << _modelRotation.zx() << ' '
            << _modelRotation.zy() << ' '
            << _modelRotation.zz();

        _entity->tryGetEntity()->setKeyValue("rotation", value.str());
    }
}

void ParticlePreview::drawAxes()
{
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_LIGHTING);

    glLineWidth(2);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

    glBegin(GL_LINES);

    glColor4f(1,0,0,0.6f);
    glVertex3f(0,0,0);
    glVertex3f(5,0,0);

    glColor4f(0,1,0,0.6f);
    glVertex3f(0,0,0);
    glVertex3f(0,5,0);

    glColor4f(0,0,1,0.6f);
    glVertex3f(0,0,0);
    glVertex3f(0,0,5);

    glEnd();
}

// Code Modification - Engine Preview
bool ParticlePreview::usesEngine() const
{
    return _engineButton && _engineButton->IsToggled();
}

void ParticlePreview::requestEnginePicture()
{
    game::EnginePictureRequest request;

    // The engine's limits. Larger pictures are stretched.
    request.width = std::clamp(_previewWidth, 16, 2048);
    request.height = std::clamp(_previewHeight, 16, 2048);
    request.time = _renderSystem->getTime();
    request.viewOrigin = _viewOrigin;
    request.viewForward = -Vector3(_modelView[2], _modelView[6], _modelView[10]);
    request.viewUp = Vector3(_modelView[1], _modelView[5], _modelView[9]);
    request.effectRotation = _modelRotation;
    request.effect = _particleNode->getParticle()->getParticleDef()->getDeclSource().contents;

    auto changed = !(request == _engineRequest);

    if (!changed && _engineRepeats >= STILL_PICTURES) return;

    if (GlobalEnginePreview().request(*this, request))
    {
        _engineRepeats = changed ? 0 : _engineRepeats + 1;
        _engineRequest = std::move(request);
    }
}

bool ParticlePreview::drawFinishedPicture()
{
    if (!usesEngine() || !GlobalEnginePreview().serves(*this)) return false;

    requestEnginePicture();

    if (_enginePicture.pixels.empty()) return false;

    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glPushClientAttrib(GL_CLIENT_PIXEL_STORE_BIT);

    glUseProgram(0);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_LIGHTING);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_ALPHA_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    // The size is that of the panel some moments ago
    glPixelZoom(static_cast<float>(_previewWidth) / _enginePicture.width,
        static_cast<float>(_previewHeight) / _enginePicture.height);
    glWindowPos2i(0, 0);
    glDrawPixels(_enginePicture.width, _enginePicture.height, GL_RGB, GL_UNSIGNED_BYTE, _enginePicture.pixels.data());

    glPopClientAttrib();
    glPopAttrib();

    return true;
}

bool ParticlePreview::canAdvanceTime()
{
    // Wait for the picture of the last step, if one is on its way
    return !usesEngine() || _engineRequest.width == 0 || !GlobalEnginePreview().serves(*this) ||
        GlobalEnginePreview().getState() != game::IEnginePreview::State::Ready ||
        _renderSystem->getTime() < _engineRequest.time + MAX_STEP;
}

std::string ParticlePreview::getInfoText()
{
    auto text = RenderPreview::getInfoText();

    if (!usesEngine() || !_particleNode) return text;

    auto& engine = GlobalEnginePreview();

    if (engine.getState() == game::IEnginePreview::State::Unavailable)
    {
        return text + " | " + fmt::format(_("Simple preview: {0}"), engine.getProblem());
    }

    if (!_enginePicture.error.empty())
    {
        return text + " | " + fmt::format(_("Simple preview: {0}"), _enginePicture.error);
    }

    return _enginePicture.pixels.empty() ?
        text + " | " + _("Simple preview while the game engine starts") : text;
}

void ParticlePreview::onEnginePicture(game::EnginePicture& picture)
{
    if (_engineRequest.width == 0)
    {
        queueDraw(); // this one was asked for before the effect was changed, the engine is free for the new one now
        return;
    }

    // With an error there are no pixels, which shows the simple preview
    _enginePicture = std::move(picture);
    queueDraw();
}

void ParticlePreview::onEngineStateChanged()
{
    if (GlobalEnginePreview().getState() != game::IEnginePreview::State::Ready)
    {
        _enginePicture = {};
        _engineRequest = {};
    }

    queueDraw();
}

void ParticlePreview::onEngineButton(wxCommandEvent& ev)
{
    registry::setValue(RKEY_USE_ENGINE, usesEngine());

    if (usesEngine() && GlobalEnginePreview().getState() == game::IEnginePreview::State::Unavailable)
    {
        GlobalEnginePreview().retry();
    }

    _engineRequest = {}; // ask for a new picture
    queueDraw();
}
// End of Code Modification - Engine Preview

void ParticlePreview::onToolItemClickRefresh(wxCommandEvent& ev)
{
	queueDraw();
}

} // namespace ui
