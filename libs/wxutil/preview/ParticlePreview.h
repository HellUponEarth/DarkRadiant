#pragma once

#include "RenderPreview.h"

#include <wx/toolbar.h>

#include "iparticles.h"
#include "iparticlenode.h"
#include "ienginepreview.h" // Code Modification - Engine Preview
#include <sigc++/connection.h> // Code Modification - Engine Preview
#include "imap.h"
#include "ui/ideclpreview.h"

#include <string>

namespace wxutil
{

/// RenderPreview widget for particle systems
class ParticlePreview :
    public RenderPreview,
    public ui::IDeclarationPreview,
    public game::IEnginePreviewClient // Code Modification - Engine Preview
{
private:
    wxToolBarToolBase* _showAxesButton;
    wxToolBarToolBase* _showWireFrameButton;
    wxToolBarToolBase* _automaticLoopButton;
	wxToolBarToolBase* _reloadButton;

    scene::IMapRootNodePtr _rootNode;

    // A particle is attached to a parent entity
    scene::INodePtr _entity;

    // Current particle node to display
    particles::IParticleNodePtr _particleNode;

    std::string _lastParticle;

    // Code Modification - Engine Preview: the game engine draws the effect, see ienginepreview.h
    wxToolBarToolBase* _engineButton = nullptr; // only if the current game runs on our engine
    game::EnginePictureRequest _engineRequest;  // the last one that was sent, empty after a change of the effect
    game::EnginePicture _enginePicture;
    int _engineRepeats = 0;
    sigc::connection _particleChanged;
    // End of Code Modification - Engine Preview

public:

    /// Construct a ParticlePreview widget.
    ParticlePreview(wxWindow* parent);

	~ParticlePreview();

    wxWindow* GetPreviewWidget() override;

    void ClearPreview() override;

    /**
     * Set the widget to display the given particle. If the particle name is the
     * empty string, the widget will release the currently displayed one.
     *
     * @param
     * String name of the particle to display.
     */
    void SetPreviewDeclName(const std::string& declName) override;

    /**
     * Get the model from the widget, in order to display properties about it.
     */
    particles::IParticleDef::Ptr getParticle()
    {
        return _particleNode ? _particleNode->getParticle()->getParticleDef()
                             : particles::IParticleDef::Ptr();
    }

protected:

    // Creates parent entity etc.
    void setupSceneGraph() override;

    AABB getSceneBounds() override;
    Vector3 getGridOrigin() override;

    bool onPreRender() override;
    void onPostRender() override;

    void onModelRotationChanged() override;

    // Code Modification - Engine Preview
    bool drawFinishedPicture() override;
    bool canAdvanceTime() override;
    std::string getInfoText() override;

    void onEnginePicture(game::EnginePicture& picture) override;
    void onEngineStateChanged() override;
    // End of Code Modification - Engine Preview

private:
    // Code Modification - Engine Preview
    bool usesEngine() const;
    void requestEnginePicture();
    void onEngineButton(wxCommandEvent& ev);
    // End of Code Modification - Engine Preview

    void drawAxes();

	void onToolItemClickRefresh(wxCommandEvent& ev);
};
typedef std::shared_ptr<ParticlePreview> ParticlePreviewPtr;

} // namespace
